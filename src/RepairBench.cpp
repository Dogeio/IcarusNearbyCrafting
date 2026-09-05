#include "NearbyCraftingInternal.hpp"

#include <NearbyCrafting/RepairMaterialCounts.hpp>

#include <DynamicOutput/DynamicOutput.hpp>
#include <Unreal/AActor.hpp>
#include <Unreal/FFrame.hpp>
#include <Unreal/UFunctionStructs.hpp>
#include <Unreal/UObjectGlobals.hpp>
#include <Unreal/UnrealInitializer.hpp>

namespace NearbyCrafting
{
    using namespace RC;
    using namespace RC::Unreal;
    using namespace Detail;

    namespace
    {
        constexpr auto materials_path = L"/Script/Icarus.RepairFunctionLibrary:GetPlayerMaterials";

        auto queue_count(void* item) -> std::int32_t&
        {
            return *reinterpret_cast<std::int32_t*>(static_cast<std::byte*>(item) + 0x30);
        }

        auto require_binding(bool valid, const char* contract) -> void
        {
            if (!valid)
            {
                throw std::runtime_error(contract);
            }
        }

        auto is_parameter(UFunction* function, FProperty* property, std::uint64_t flags) -> bool
        {
            constexpr auto parameter_flags = CPF_Parm | CPF_OutParm | CPF_ConstParm | CPF_ReferenceParm | CPF_ReturnParm;
            return property && property_fits_parameter_buffer(function, property) &&
                (property->GetPropertyFlags() & parameter_flags) == flags;
        }

        auto is_object(FProperty* property, UClass* expected) -> bool
        {
            return property && expected && property->IsA<FObjectProperty>() &&
                property->GetSize() == sizeof(UObject*) &&
                static_cast<FObjectPropertyBase*>(property)->GetPropertyClass().Get() == expected;
        }

        auto is_int_member(UStruct* structure, FProperty* property) -> bool
        {
            return property && property->IsA<FIntProperty>() &&
                property->GetSize() == sizeof(std::int32_t) && property_fits_struct(structure, property);
        }

        auto is_struct(FProperty* property, UScriptStruct* expected) -> bool
        {
            return property && expected && property->IsA<FStructProperty>() &&
                static_cast<FStructProperty*>(property)->GetStruct().Get() == expected &&
                property->GetSize() == expected->GetPropertiesSize();
        }

        auto is_struct_array(FProperty* property, UScriptStruct* expected) -> bool
        {
            return property && property->IsA<FArrayProperty>() &&
                property->GetSize() == sizeof(FScriptArray) &&
                static_cast<FArrayProperty*>(property)->GetArrayFlags() == EArrayPropertyFlags::None &&
                is_struct(static_cast<FArrayProperty*>(property)->GetInner(), expected);
        }

        auto checked_array(FProperty* property, void* value) -> FScriptArrayHelper
        {
            auto* array_property = static_cast<FArrayProperty*>(property);
            auto* inner = array_property->GetInner();
            if (!validate_script_array(
                    static_cast<FScriptArray*>(value), inner->GetElementSize(),
                    maximum_reasonable_item_count, inner->GetMinAlignment()))
            {
                throw std::runtime_error("invalid Repair Bench array");
            }
            return FScriptArrayHelper{array_property, value};
        }
    }

    auto NearbyCraftingMod::install_repair_bench_hook() -> bool
    {
        auto* function = UObjectGlobals::StaticFindObject<UFunction*>(nullptr, nullptr, materials_path);
        auto* library = UObjectGlobals::StaticFindObject<UClass*>(
            nullptr, nullptr, L"/Script/Icarus.RepairFunctionLibrary");
        auto* repair_item = UObjectGlobals::StaticFindObject<UScriptStruct*>(
            nullptr, nullptr, L"/Script/Icarus.RepairableItem");
        auto* queue_item = UObjectGlobals::StaticFindObject<UScriptStruct*>(
            nullptr, nullptr, queue_item_struct_path);
        auto* row = UObjectGlobals::StaticFindObject<UScriptStruct*>(
            nullptr, nullptr, items_static_row_handle_struct_path);
        auto* stacks = UObjectGlobals::StaticFindObject<UScriptStruct*>(
            nullptr, nullptr, L"/Script/Icarus.FindAllStacksResult");
        require_binding(function, "GetPlayerMaterials function missing");
        require_binding(library, "RepairFunctionLibrary class missing");
        require_binding(repair_item, "RepairableItem struct missing");
        require_binding(queue_item, "QueueItem struct missing");
        require_binding(row, "ItemsStaticRowHandle struct missing");
        require_binding(stacks, "FindAllStacksResult struct missing");
        require_binding(m_icarus_player_character_class, "IcarusPlayerCharacter class missing");
        require_binding(function->HasAllFunctionFlags(FUNC_Native | FUNC_Static) &&
            function->GetOuterPrivate() == library && has_sane_parameter_buffer(function) &&
            !function->GetReturnProperty(), "GetPlayerMaterials function contract mismatch");
        const auto native_layout_matches = queue_item->GetPropertiesSize() == 0x48 && queue_item->GetMinAlignment() == 8 &&
            queue_item->HasAllStructFlags(static_cast<EStructFlags>(STRUCT_Native | STRUCT_CopyNative)) &&
            row->GetPropertiesSize() == 0x18 && row->GetMinAlignment() == 4;
        if (!native_layout_matches)
        {
            Output::send<LogLevel::Warning>(
                STR("[NearbyCrafting] Repair Bench layout: QueueItem size={} alignment={} flags=0x{:X}; ItemsStaticRowHandle size={} alignment={}. Expected 72/8, native-copy flags, and 24/4.\n"),
                queue_item->GetPropertiesSize(), queue_item->GetMinAlignment(),
                static_cast<std::uint32_t>(queue_item->GetStructFlags()), row->GetPropertiesSize(), row->GetMinAlignment());
            throw std::runtime_error("QueueItem native layout or copy contract mismatch");
        }
        for (auto* property : TFieldRange<FProperty>(queue_item, EFieldIterationFlags::IncludeDeprecated))
        {
            static_cast<void>(property);
            throw std::runtime_error("QueueItem unexpectedly contains reflected members");
        }

        RepairBenchBindings bindings{};
        bindings.character = function->FindProperty(FName(L"Character"));
        bindings.repair_list = function->FindProperty(FName(L"RepairListIn"));
        bindings.materials_out = function->FindProperty(FName(L"MaterialsOut"));
        bindings.repair_materials = repair_item->FindProperty(FName(L"RepairMaterials"));
        auto* interacting_deployable = m_icarus_player_character_class->FindProperty(
            FName(L"CurrentlyInteractingWithDeployable"));
        auto* deployable_class = UObjectGlobals::StaticFindObject<UClass*>(
            nullptr, nullptr, L"/Script/Icarus.Deployable");
        bindings.find_stacks = UObjectGlobals::StaticFindObject<UFunction*>(
            nullptr, nullptr, L"/Script/Icarus.Inventory:FindAllUniqueStacks");
        require_binding(is_object(bindings.character, m_icarus_player_character_class) &&
            is_parameter(function, bindings.character, CPF_Parm | CPF_ConstParm),
            "GetPlayerMaterials.Character contract mismatch");
        require_binding(is_struct_array(bindings.repair_list, repair_item) &&
            is_parameter(function, bindings.repair_list, CPF_Parm | CPF_OutParm | CPF_ConstParm | CPF_ReferenceParm),
            "GetPlayerMaterials.RepairListIn contract mismatch");
        require_binding(is_struct_array(bindings.materials_out, queue_item) &&
            is_parameter(function, bindings.materials_out, CPF_Parm | CPF_OutParm | CPF_ReferenceParm),
            "GetPlayerMaterials.MaterialsOut contract mismatch");
        require_binding(has_exact_parameters(function, {bindings.character, bindings.repair_list, bindings.materials_out}),
            "GetPlayerMaterials parameter list mismatch");
        require_binding(is_struct_array(bindings.repair_materials, queue_item) &&
            property_fits_struct(repair_item, bindings.repair_materials), "RepairableItem.RepairMaterials contract mismatch");
        require_binding(is_object(interacting_deployable, deployable_class) &&
            property_fits_struct(m_icarus_player_character_class, interacting_deployable),
            "IcarusPlayerCharacter.CurrentlyInteractingWithDeployable contract mismatch");
        require_binding(bindings.find_stacks && bindings.find_stacks->HasAnyFunctionFlags(FUNC_Native) &&
            !bindings.find_stacks->HasAnyFunctionFlags(FUNC_Static) &&
            bindings.find_stacks->GetOuterPrivate() == m_inventory_class && has_sane_parameter_buffer(bindings.find_stacks),
            "Inventory.FindAllUniqueStacks function contract mismatch");
        bindings.stacks_item = bindings.find_stacks->FindProperty(FName(L"ItemStaticRow"));
        bindings.stacks_return = bindings.find_stacks->GetReturnProperty();
        bindings.stacks_count = stacks->FindProperty(FName(L"TotalStacksCount"));
        require_binding(is_struct(bindings.stacks_item, row) &&
            is_parameter(bindings.find_stacks, bindings.stacks_item, CPF_Parm),
            "FindAllUniqueStacks.ItemStaticRow contract mismatch");
        require_binding(is_struct_array(bindings.stacks_return, stacks) &&
            is_parameter(bindings.find_stacks, bindings.stacks_return, CPF_Parm | CPF_OutParm | CPF_ReturnParm),
            "FindAllUniqueStacks.ReturnValue contract mismatch");
        require_binding(has_exact_parameters(bindings.find_stacks, {bindings.stacks_item, bindings.stacks_return}),
            "FindAllUniqueStacks parameter list mismatch");
        require_binding(is_int_member(stacks, bindings.stacks_count), "FindAllStacksResult.TotalStacksCount contract mismatch");

        auto binding = std::make_unique<HookBinding>();
        binding->lifetime = m_callback_lifetime;
        binding->function = function;
        binding->function_path = materials_path;
        // Reserve before publishing a callback so ownership cannot be lost to an
        // allocation failure. Normal hook cleanup also removes this post-hook.
        m_hooks.reserve(m_hooks.size() + 1);
        m_repair_bench_bindings = bindings;
        binding->callback_id = function->RegisterPostHook(&NearbyCraftingMod::repair_bench_post_hook, binding.get());
        if (binding->callback_id <= 0)
        {
            m_repair_bench_bindings = {};
            throw std::runtime_error("GetPlayerMaterials post-hook registration failed");
        }
        m_hooks.emplace_back(std::move(binding));
        Output::send<LogLevel::Verbose>(STR("[NearbyCrafting] Installed Repair Bench material-count hook.\n"));
        return true;
    }

    auto NearbyCraftingMod::repair_bench_post_hook(
        UnrealScriptFunctionCallableContext& context, void* custom_data) -> void
    {
        auto* binding = static_cast<HookBinding*>(custom_data);
        if (!binding)
        {
            return;
        }
        CallbackLease lease{binding->lifetime};
        auto* owner = lease.get();
        if (!owner || !IsInGameThreadRaw() || !owner->m_initialized.load(std::memory_order_acquire) ||
            !owner->m_config.enabled || !owner->m_config.repairs_enabled)
        {
            return;
        }
        try
        {
            owner->augment_repair_bench_materials(context, binding->function);
        }
        catch (...)
        {
            if (!owner->m_hook_error_logged)
            {
                owner->m_hook_error_logged = true;
                Output::send<LogLevel::Warning>(
                    STR("[NearbyCrafting] Repair Bench material counts could not be expanded safely; original counts retained.\n"));
            }
        }
    }

    auto NearbyCraftingMod::augment_repair_bench_materials(
        UnrealScriptFunctionCallableContext& context, UFunction* function) -> void
    {
        const auto& b = m_repair_bench_bindings;
        auto* locals = context.TheStack.Locals();
        if (!locals || !is_accessible_memory(locals, function->GetParmsSize()))
        {
            return;
        }
        auto* player = *b.character->ContainerPtrToValuePtr<UObject*>(locals);
        if (!is_live_uobject(player) || !player->IsA(m_icarus_player_character_class))
        {
            return;
        }
        auto* bench = read_object_property(
            player, L"CurrentlyInteractingWithDeployable", AActor::StaticClass());
        // GetPlayerMaterials already counts all inventories belonging to the
        // character and the currently open deployable. Use the existing native
        // repair hook's player cache, then skip those already-counted owners.
        TArray<UObject*> nearby{};
        append_nearby_inventories(player, nearby, materials_path);
        if (nearby.Num() == 0)
        {
            return;
        }

        // UE4SS's native post-hook exposes const-ref and output values through
        // OutParms, not through the temporary Locals copies.
        auto* repair_list = FindOutParamValueAddress(context.TheStack, b.repair_list);
        auto* materials_out = FindOutParamValueAddress(context.TheStack, b.materials_out);
        if (!repair_list || !materials_out || !is_accessible_memory(materials_out, sizeof(FScriptArray), true))
        {
            return;
        }
        auto repairs = checked_array(b.repair_list, repair_list);
        static_cast<void>(checked_array(b.materials_out, materials_out));
        ReflectedValue staged{b.materials_out, materials_out};
        auto output = checked_array(b.materials_out, staged.data());
        const auto same_row = [&b](const void* left, const void* right) { return b.stacks_item->Identical(left, right); };
        RepairMaterialCounts<const void*, decltype(same_row)> additions{maximum_reasonable_item_count, same_row};
        for (std::int32_t index = 0; index < repairs.Num(); ++index)
        {
            auto required = checked_array(b.repair_materials,
                b.repair_materials->ContainerPtrToValuePtr<void>(repairs.GetRawPtr(index)));
            for (std::int32_t material = 0; material < required.Num(); ++material)
            {
                auto* row = required.GetRawPtr(material); // FQueueItem::Item is its first member.
                additions.request(row);
            }
        }

        for (std::size_t index = 0; index < additions.entries().size(); ++index)
        {
            const auto& entry = additions.entries()[index];
            const auto* row = entry.row;
            for (auto* inventory : nearby)
            {
                auto* actor = get_component_owner(inventory);
                if (!is_live_uobject(inventory) || !inventory->IsA(m_inventory_class) ||
                    !actor || actor == player || actor == bench)
                {
                    continue;
                }
                ReflectedParameters parameters{b.find_stacks};
                b.stacks_item->CopyCompleteValue(
                    b.stacks_item->ContainerPtrToValuePtr<void>(parameters.data()), row);
                inventory->ProcessEvent(b.find_stacks, parameters.data());
                auto found = checked_array(b.stacks_return,
                    b.stacks_return->ContainerPtrToValuePtr<void>(parameters.data()));
                for (std::int32_t stack = 0; stack < found.Num(); ++stack)
                {
                    const auto count = *b.stacks_count->ContainerPtrToValuePtr<std::int32_t>(found.GetRawPtr(stack));
                    additions.add(index, count);
                }
            }
            if (entry.count == 0)
            {
                continue;
            }
            std::int32_t output_index{};
            for (; output_index < output.Num(); ++output_index)
            {
                if (b.stacks_item->Identical(row, output.GetRawPtr(output_index)))
                {
                    break;
                }
            }
            if (output_index == output.Num())
            {
                if (output.Num() >= maximum_reasonable_item_count)
                {
                    return;
                }
                // The pinned UE4SS runtime does not export the memory-image
                // allocator used by FScriptArrayHelper::AddValue. These reflected
                // arrays are verified above to use the ordinary heap allocator.
                auto* inner = static_cast<FArrayProperty*>(b.materials_out)->GetInner();
                output_index = static_cast<FScriptArray*>(staged.data())->Add(
                    1, inner->GetElementSize(), inner->GetMinAlignment());
                inner->InitializeValue(output.GetRawPtr(output_index));
                b.stacks_item->CopyCompleteValue(output.GetRawPtr(output_index), row);
                queue_count(output.GetRawPtr(output_index)) = 0;
            }
            auto& count = queue_count(output.GetRawPtr(output_index));
            count = additions.combined(count, entry.count);
        }
        // Commit only after every query succeeds. No item or inventory is mutated;
        // actual repairs still validate and consume through the native repair hook.
        b.materials_out->CopyCompleteValue(materials_out, staged.data());
    }
}
