#include <NearbyCrafting/RepairMaterialCounts.hpp>

#include <iostream>
#include <limits>
#include <string>

namespace
{
    int failures{};

    auto expect(bool condition, const char* message) -> void
    {
        if (!condition)
        {
            ++failures;
            std::cerr << "FAILED: " << message << '\n';
        }
    }

    template <typename Function>
    auto expect_rejected(Function function, const char* message) -> void
    {
        try
        {
            function();
            expect(false, message);
        }
        catch (const std::runtime_error&)
        {
        }
    }
}

auto main() -> int
{
    // Reflected handles for the same material can have different addresses.
    const auto same_row = [](const std::string* left, const std::string* right) { return *left == *right; };
    using Counts = NearbyCrafting::RepairMaterialCounts<const std::string*, decltype(same_row)>;
    const std::string iron{"Iron"}, second_iron{"Iron"}, wood{"Wood"}, kit{"WorkshopRepairKit"};
    Counts counts{3, same_row};
    expect(counts.entries().empty(), "an empty repair list has no material queries");
    counts.request(&iron);
    counts.request(&second_iron);
    counts.request(&wood);
    counts.request(&kit);
    expect(counts.entries().size() == 3, "repeated repair ingredients are queried once by value");
    expect(counts.entries()[0].row == &iron && counts.entries()[2].row == &kit,
        "first-seen material order is stable, including Workshop Repair Kits");

    counts.add(0, 4);
    counts.add(0, 6);
    counts.add(1, 0);
    counts.add(2, 1);
    expect(counts.entries()[0].count == 10, "materials in multiple sources add together");
    expect(counts.entries()[1].count == 0, "missing materials do not become available");
    expect(counts.entries()[2].count == 1, "a single repair kit stays a single kit");
    expect(counts.entries()[0].count >= 7 && counts.entries()[0].count < 2 * 7,
        "shared materials sufficient for one repair are not counted twice for two items");
    expect(Counts::combined(3, counts.entries()[0].count) == 13,
        "nearby counts augment existing vanilla counts");
    expect(Counts::combined(0, 10) == 10, "a previously absent material has no phantom initial count");
    expect(Counts::combined(5, 0) == 5, "empty nearby sources preserve vanilla counts");

    counts.request(&second_iron);
    expect(counts.entries()[0].count == 10, "duplicate requests at the limit do not reset counts");
    const std::string extra{"Copper"};
    expect_rejected([&] { counts.request(&extra); }, "excess distinct materials must be rejected");
    expect(counts.entries().size() == 3 && counts.entries()[0].count == 10,
        "a rejected request leaves the counting plan intact");
    expect_rejected([&] { counts.add(0, -1); }, "negative native stack counts must be rejected");
    expect(counts.entries()[0].count == 10, "invalid native counts do not modify an accepted total");
    expect_rejected([] { static_cast<void>(Counts::combined(-1, 10)); }, "negative vanilla counts must be rejected");

    constexpr auto maximum = std::numeric_limits<std::int32_t>::max();
    counts.add(0, maximum);
    counts.add(0, maximum);
    expect(counts.entries()[0].count == maximum, "large inventory totals saturate without wrapping");
    expect(Counts::combined(maximum - 1, maximum) == maximum,
        "merging nearby and vanilla counts cannot overflow");
    expect_rejected([&] { counts.add(0, -1); }, "saturation must not hide later invalid counts");
    Counts empty{0, same_row};
    expect_rejected([&] { empty.request(&iron); }, "zero capacity accepts no material requests");

    if (!failures)
    {
        std::cout << "Repair material counting regressions passed.\n";
    }
    return failures ? 1 : 0;
}
