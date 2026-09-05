#pragma once

#include <algorithm>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <vector>

namespace NearbyCrafting
{
    // Small, engine-independent counting plan. Row identity is supplied by the
    // caller; reflected row handles must be compared by value, not address.
    template <typename Row, typename Equal>
    class RepairMaterialCounts
    {
    public:
        struct Entry
        {
            Row row;
            std::int32_t count{};
        };

        RepairMaterialCounts(std::size_t limit, Equal equal) : m_limit(limit), m_equal(equal) {}

        auto request(Row row) -> void
        {
            if (std::ranges::any_of(m_entries, [&](const Entry& entry) { return m_equal(row, entry.row); }))
            {
                return;
            }
            if (m_entries.size() >= m_limit)
            {
                throw std::runtime_error("too many distinct repair materials");
            }
            m_entries.push_back({row, 0});
        }

        [[nodiscard]] auto entries() const -> const std::vector<Entry>& { return m_entries; }

        auto add(std::size_t index, std::int32_t count) -> void
        {
            m_entries.at(index).count = combined(m_entries.at(index).count, count);
        }

        [[nodiscard]] static auto combined(std::int32_t original, std::int32_t additional) -> std::int32_t
        {
            if (original < 0 || additional < 0)
            {
                throw std::runtime_error("negative repair material count");
            }
            return static_cast<std::int32_t>(std::min<std::int64_t>(
                static_cast<std::int64_t>(original) + additional,
                std::numeric_limits<std::int32_t>::max()));
        }

    private:
        std::size_t m_limit;
        Equal m_equal;
        std::vector<Entry> m_entries;
    };
}
