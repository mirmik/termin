#include <termin/gui_native/ui_document_asset.hpp>

#include <algorithm>
#include <mutex>
#include <stdexcept>
#include <unordered_map>
#include <utility>

#include <tcbase/tc_log.h>
#include <tcbase/tc_resource.h>
#include <tcbase/tc_trent_json.hpp>

namespace termin::gui_native {
    namespace detail {

        struct AssetSlot {
            std::uint32_t generation = 1;
            std::shared_ptr<const UiDocumentAsset> declaration;
            std::shared_ptr<const UiDocumentAsset> leased_recipe;
            std::shared_ptr<const UiDocumentAssetLease::CompiledLoader> loader;
            std::size_t leases = 0;
            bool loading = false;

            std::shared_ptr<const UiDocumentAsset> current() const {
                if (leased_recipe && (!declaration || declaration->revision() == 0)) {
                    return leased_recipe;
                }
                return declaration;
            }
        };

        struct UiDocumentAssetRegistry {
            std::mutex mutex;
            std::vector<AssetSlot> slots;
            std::unordered_map<std::string, std::uint32_t> uuids;
        };
    } // namespace detail

    namespace {
        using detail::AssetSlot;
        using detail::UiDocumentAssetRegistry;

        const std::shared_ptr<UiDocumentAssetRegistry>& asset_registry() {
            static const auto registry = std::make_shared<UiDocumentAssetRegistry>();
            return registry;
        }

        AssetSlot* resolve_slot_locked(UiDocumentAssetRegistry& registry, UiDocumentAssetHandle handle) {
            if (handle.index >= registry.slots.size()) {
                return nullptr;
            }
            AssetSlot& slot = registry.slots[handle.index];
            if (slot.generation != handle.generation || !slot.current()) {
                return nullptr;
            }
            return &slot;
        }

        void reset_slot_locked(AssetSlot& slot) {
            slot.declaration.reset();
            slot.leased_recipe.reset();
            slot.loader.reset();
            slot.leases = 0;
            slot.loading = false;
            if (++slot.generation == 0) {
                slot.generation = 1;
            }
        }

        void retire_unowned_slot_locked(UiDocumentAssetRegistry& registry, AssetSlot& slot, const std::string& uuid) {
            if (!slot.current()) {
                registry.uuids.erase(uuid);
                reset_slot_locked(slot);
            }
        }

        tc::trent encode_node(const UiScriptNode& node) {
            tc::trent encoded = tc::trent::dict();
            encoded.set("type", node.type_name);
            if (!node.name.empty()) {
                encoded.set("name", node.name);
            }
            for (const auto property : node.properties.as_dict()) {
                encoded.set(property.key ? property.key : "", tc::trent_view(property.value));
            }
            if (!node.variants.empty()) {
                tc::trent variants = tc::trent::list();
                for (const UiScriptVariant& variant : node.variants) {
                    tc::trent encoded_variant = tc::trent::dict();
                    encoded_variant.set("when", tc::trent::copy_of(variant.selector.raw()));
                    encoded_variant.set("set", tc::trent::copy_of(variant.overrides.raw()));
                    if (variant.priority != 0) {
                        encoded_variant.set("priority", variant.priority);
                    }
                    variants.push_back(std::move(encoded_variant));
                }
                encoded.set("variants", std::move(variants));
            }
            if (!node.children.empty()) {
                tc::trent children = tc::trent::list();
                for (const UiScriptNode& child : node.children) {
                    children.push_back(encode_node(child));
                }
                encoded.set("children", std::move(children));
            }
            return encoded;
        }

        tc::trent encode_recipe(const UiScriptDescription& description) {
            tc::trent recipe = tc::trent::dict();
            recipe.set("uiscript", static_cast<std::int64_t>(description.version));
            recipe.set("root", encode_node(description.root));
            return recipe;
        }

        std::vector<std::string> string_list(tc::trent_view value, const std::string& path) {
            if (!value.is_list()) {
                throw UiScriptError(path + ": expected a list");
            }
            std::vector<std::string> result;
            result.reserve(value.size());
            for (std::size_t index = 0; index < value.size(); ++index) {
                if (!value[index].is_string() || value[index].as_string().empty()) {
                    throw UiScriptError(path + "[" + std::to_string(index) + "]: expected a non-empty string");
                }
                result.push_back(value[index].as_string());
            }
            return result;
        }

        std::shared_ptr<UiDocumentAsset> build_source_asset(std::string uuid,
                                                            std::string name,
                                                            std::string source_identity,
                                                            const std::string& source,
                                                            std::uint64_t revision) {
            if (uuid.empty()) {
                throw UiScriptError("ui document asset UUID must not be empty");
            }
            UiScriptDescription description;
            try {
                description = UiScriptParser().parse(source);
            } catch (const std::exception& error) {
                throw UiScriptError((source_identity.empty() ? std::string("<memory>") : source_identity) + ": " +
                                    error.what());
            }
            const std::string asset_name = name.empty() ? uuid : std::move(name);
            return std::make_shared<UiDocumentAsset>(
                std::move(uuid), asset_name, std::move(source_identity), revision, std::move(description));
        }

        std::shared_ptr<UiDocumentAsset> build_compiled_asset(const std::string& compiled_json,
                                                              const std::string& expected_uuid) {
            tc::trent payload;
            try {
                payload = tc::json::parse(compiled_json);
            } catch (const std::exception& error) {
                throw UiScriptError(std::string("invalid compiled UI document JSON: ") + error.what());
            }
            if (!payload.is_dict()) {
                throw UiScriptError("compiled_ui_document: expected a mapping");
            }
            const tc::trent_view schema = payload["ui_document_asset"];
            if (!schema.is_integer() || schema.as_integer() != UI_DOCUMENT_ASSET_SCHEMA_VERSION) {
                throw UiScriptError("compiled_ui_document.ui_document_asset: expected schema version " +
                                    std::to_string(UI_DOCUMENT_ASSET_SCHEMA_VERSION));
            }
            const tc::trent_view uuid = payload["uuid"];
            if (!uuid.is_string() || uuid.as_string().empty()) {
                throw UiScriptError("compiled_ui_document.uuid: expected a non-empty string");
            }
            if (!expected_uuid.empty() && uuid.as_string() != expected_uuid) {
                throw UiScriptError("compiled_ui_document.uuid: manifest UUID '" + expected_uuid +
                                    "' does not match payload UUID '" + uuid.as_string() + "'");
            }
            const tc::trent_view recipe = payload["recipe"];
            if (!recipe.is_dict()) {
                throw UiScriptError("compiled_ui_document.recipe: expected a mapping");
            }

            const std::string asset_uuid = uuid.as_string();
            const std::string asset_name = payload["name"].is_string() ? payload["name"].as_string() : asset_uuid;
            const std::string source_identity =
                payload["source_identity"].is_string() ? payload["source_identity"].as_string() : std::string{};
            const tc::trent_view revision = payload["revision"];
            if (!revision.is_integer() || revision.as_integer() <= 0) {
                throw UiScriptError("compiled_ui_document.revision: expected an integer >= 1");
            }
            UiScriptDescription description = UiScriptParser().parse_document(recipe);

            const std::vector<std::string> encoded_dependencies =
                string_list(payload["type_dependencies"], "compiled_ui_document.type_dependencies");
            if (encoded_dependencies != description.type_dependencies) {
                throw UiScriptError("compiled_ui_document.type_dependencies: payload does not match recipe");
            }
            return std::make_shared<UiDocumentAsset>(asset_uuid,
                                                     asset_name,
                                                     source_identity,
                                                     static_cast<std::uint64_t>(revision.as_integer()),
                                                     std::move(description));
        }

        bool same_source(const UiDocumentAsset& left, const UiDocumentAsset& right) {
            return left.source_identity().empty() || right.source_identity().empty() ||
                   left.source_identity() == right.source_identity();
        }

        UiDocumentAssetHandle register_asset(UiDocumentAssetRegistry& registry,
                                             std::shared_ptr<const UiDocumentAsset> asset,
                                             bool declared,
                                             std::shared_ptr<const UiDocumentAssetLease::CompiledLoader> loader = {}) {
            std::unique_lock lock(registry.mutex);
            auto& slots = registry.slots;
            auto& uuids = registry.uuids;
            const auto found = uuids.find(asset->uuid());
            std::uint32_t index;
            if (found != uuids.end()) {
                index = found->second;
                // Overlapping registrations have to prove that their recipes
                // agree. Never silently replace another package's provider.
                const bool pending = static_cast<bool>(slots[index].loader);
                if ((loader && (pending || slots[index].current()->revision())) || (pending && asset->revision())) {
                    const UiDocumentAssetHandle handle{index, slots[index].generation};
                    lock.unlock();
                    if (pending && !TcUiDocumentAsset(handle).resolve())
                        return {};
                    if (loader) {
                        asset = build_compiled_asset((*loader)(), asset->uuid());
                        loader.reset();
                    }
                    lock.lock();
                    auto* original = resolve_slot_locked(registry, handle);
                    if (!original || original->loader || !original->current()->revision()) {
                        lock.unlock();
                        tc_log_error("[gui-native-ui-asset] registration changed while comparing '%s'",
                                     asset->uuid().c_str());
                        return {};
                    }
                }
                const auto existing = slots[index].current();
                if (!same_source(*existing, *asset)) {
                    lock.unlock();
                    tc_log_error("[gui-native-ui-asset] UUID collision for '%s'", asset->uuid().c_str());
                    return {};
                }
                if (existing->revision() && asset->revision()) {
                    if (existing->compiled_json(-1) != asset->compiled_json(-1)) {
                        lock.unlock();
                        tc_log_error("[gui-native-ui-asset] conflicting compiled recipes for '%s'", asset->uuid().c_str());
                        return {};
                    }
                    asset = existing;
                }
            } else {
                for (index = 0; index < slots.size(); ++index) {
                    if (!slots[index].current()) {
                        break;
                    }
                }
                if (index == slots.size()) {
                    slots.push_back({});
                }
                uuids.emplace(asset->uuid(), index);
            }

            AssetSlot& slot = slots[index];
            if (declared) {
                // A reference may precede the project index. Let the source record
                // supply its name and path without replacing an already parsed recipe.
                if (!slot.declaration || asset->revision() ||
                    (slot.declaration->revision() == 0 && !asset->source_identity().empty())) {
                    slot.declaration = std::move(asset);
                }
            } else {
                slot.leased_recipe = std::move(asset);
                slot.loader = std::move(loader);
                ++slot.leases;
            }
            return {index, slot.generation};
        }

    } // namespace

    bool UiDocumentAssetHandle::valid() const {
        auto& registry = *asset_registry();
        std::lock_guard lock(registry.mutex);
        return resolve_slot_locked(registry, *this) != nullptr;
    }

    UiDocumentAsset::UiDocumentAsset(std::string uuid, std::string name, std::string source_identity)
        : uuid_(std::move(uuid)), name_(std::move(name)), source_identity_(std::move(source_identity)) {}

    UiDocumentAsset::UiDocumentAsset(std::string uuid,
                                     std::string name,
                                     std::string source_identity,
                                     std::uint64_t revision,
                                     UiScriptDescription description)
        : uuid_(std::move(uuid)),
          name_(std::move(name)),
          source_identity_(std::move(source_identity)),
          revision_(revision),
          description_(std::move(description)) {}

    std::string UiDocumentAsset::compiled_json(int indent) const {
        tc::trent payload = tc::trent::dict();
        payload.set("ui_document_asset", static_cast<std::int64_t>(UI_DOCUMENT_ASSET_SCHEMA_VERSION));
        payload.set("uuid", uuid_);
        payload.set("name", name_);
        payload.set("source_identity", source_identity_);
        payload.set("revision", static_cast<std::int64_t>(revision_));
        tc::trent dependencies = tc::trent::list();
        for (const std::string& dependency : type_dependencies()) {
            dependencies.push_back(dependency);
        }
        payload.set("type_dependencies", std::move(dependencies));
        payload.set("recipe", encode_recipe(description()));
        return tc::json::dump(payload, indent);
    }

    bool TcUiDocumentAsset::valid() const {
        return handle_.valid();
    }

    std::shared_ptr<const UiDocumentAsset> TcUiDocumentAsset::metadata() const {
        auto& registry = *asset_registry();
        std::lock_guard lock(registry.mutex);
        const auto* slot = resolve_slot_locked(registry, handle_);
        return slot ? slot->current() : nullptr;
    }

    bool TcUiDocumentAsset::is_loaded() const {
        return revision() != 0;
    }

    std::shared_ptr<const UiDocumentAsset> TcUiDocumentAsset::resolve() const {
        auto& registry = *asset_registry();
        const auto handle = handle_;
        std::shared_ptr<const UiDocumentAsset> declared;
        std::shared_ptr<const UiDocumentAssetLease::CompiledLoader> loader;
        {
            std::unique_lock lock(registry.mutex);
            auto* slot = resolve_slot_locked(registry, handle);
            if (!slot)
                return {};
            declared = slot->current();
            if (declared->revision())
                return declared;
            if (slot->loading) {
                lock.unlock();
                tc_log_error("[gui-native-ui-asset] load already in progress for '%s'", declared->uuid().c_str());
                return {};
            }
            loader = slot->loader;
            slot->loading = true;
        }

        // The loader may re-enter this registry, grow it, or remove this handle.
        std::shared_ptr<const UiDocumentAsset> compiled;
        bool requested = false;
        try {
            if (loader)
                compiled = build_compiled_asset((*loader)(), declared->uuid());
            else
                requested = tc_resource_request_load(declared->uuid().c_str());
        } catch (const std::exception& error) {
            tc_log_error("[gui-native-ui-asset] failed to load '%s': %s", declared->uuid().c_str(), error.what());
        } catch (...) {
            tc_log_error("[gui-native-ui-asset] unknown error loading '%s'", declared->uuid().c_str());
        }
        {
            std::unique_lock lock(registry.mutex);
            if (auto* slot = resolve_slot_locked(registry, handle)) {
                slot->loading = false;
                if (compiled && slot->loader == loader && slot->current() == declared) {
                    if (slot->declaration && !same_source(*slot->declaration, *compiled)) {
                        lock.unlock();
                        tc_log_error("[gui-native-ui-asset] UUID collision for '%s'", declared->uuid().c_str());
                        return {};
                    }
                    slot->leased_recipe = std::move(compiled);
                    slot->loader.reset();
                    return slot->leased_recipe;
                }
                const auto asset = slot->current();
                if (requested && asset->revision())
                    return asset;
            }
        }
        tc_log_error("[gui-native-ui-asset] no compiled recipe after loading '%s'", declared->uuid().c_str());
        return {};
    }

    std::string TcUiDocumentAsset::uuid() const {
        const auto asset = metadata();
        return asset ? asset->uuid() : std::string{};
    }

    std::string TcUiDocumentAsset::name() const {
        const auto asset = metadata();
        return asset ? asset->name() : std::string{};
    }

    std::string TcUiDocumentAsset::source_identity() const {
        const auto asset = metadata();
        return asset ? asset->source_identity() : std::string{};
    }

    std::uint64_t TcUiDocumentAsset::revision() const {
        const auto asset = metadata();
        return asset ? asset->revision() : 0;
    }

    tc_value TcUiDocumentAsset::serialize_to_value() const {
        tc_value result = tc_value_dict_new();
        const auto asset = metadata();
        if (!asset) {
            return result;
        }
        tc_value_dict_set(&result, "uuid", tc_value_string(asset->uuid().c_str()));
        tc_value_dict_set(&result, "name", tc_value_string(asset->name().c_str()));
        return result;
    }

    void TcUiDocumentAsset::deserialize_from(const tc_value* data, void*) {
        handle_ = {};
        if (!data || data->type != TC_VALUE_DICT)
            return;
        const auto* uuid = tc_value_dict_get(const_cast<tc_value*>(data), "uuid");
        if (!uuid || uuid->type != TC_VALUE_STRING || !uuid->data.s || !uuid->data.s[0])
            return;
        *this = from_uuid(uuid->data.s);
        if (!valid()) {
            const auto* name = tc_value_dict_get(const_cast<tc_value*>(data), "name");
            *this = declare(uuid->data.s, name && name->type == TC_VALUE_STRING && name->data.s ? name->data.s : "");
        }
    }

    LoadedUiScript TcUiDocumentAsset::instantiate(TcDocument document) const {
        const auto asset = resolve();
        if (!asset) {
            throw UiScriptError("cannot instantiate an invalid native UI document asset handle");
        }
        try {
            return UiScriptLoader().materialize(asset->description(), document);
        } catch (const std::exception& error) {
            throw UiScriptError(
                (asset->source_identity().empty() ? std::string("<memory>") : asset->source_identity()) + ": " +
                error.what());
        }
    }

    LoadedUiScript TcUiDocumentAsset::reload_instance(LoadedUiScript& loaded) const {
        const auto asset = resolve();
        if (!asset) {
            throw UiScriptError("cannot reload from an invalid native UI document asset handle");
        }
        try {
            return UiScriptLoader().reload(loaded, asset->description());
        } catch (const std::exception& error) {
            throw UiScriptError(
                (asset->source_identity().empty() ? std::string("<memory>") : asset->source_identity()) + ": " +
                error.what());
        }
    }

    bool TcUiDocumentAsset::reload_source(const std::string& source) {
        const auto current = metadata();
        if (!current) {
            tc_log_error("[gui-native-ui-asset] cannot reload an invalid asset handle");
            return false;
        }

        std::shared_ptr<UiDocumentAsset> replacement;
        try {
            replacement = build_source_asset(
                current->uuid(), current->name(), current->source_identity(), source, current->revision() + 1);
        } catch (const std::exception& error) {
            tc_log_error("[gui-native-ui-asset] failed to reload '%s' from '%s': %s",
                         current->uuid().c_str(),
                         current->source_identity().c_str(),
                         error.what());
            return false;
        }

        auto& registry = *asset_registry();
        std::lock_guard lock(registry.mutex);
        auto* slot = resolve_slot_locked(registry, handle_);
        if (!slot || slot->current() != current) {
            tc_log_error("[gui-native-ui-asset] asset '%s' changed during reload", current->uuid().c_str());
            return false;
        }
        if (slot->declaration)
            slot->declaration = std::move(replacement);
        else
            slot->leased_recipe = std::move(replacement);
        return true;
    }

    bool TcUiDocumentAsset::remove() {
        auto& registry = *asset_registry();
        std::lock_guard lock(registry.mutex);
        auto* slot = resolve_slot_locked(registry, handle_);
        if (!slot || !slot->declaration) {
            return false;
        }
        const auto previous = std::move(slot->declaration);
        retire_unowned_slot_locked(registry, *slot, previous->uuid());
        handle_ = {};
        return true;
    }

    TcUiDocumentAsset TcUiDocumentAsset::declare(std::string uuid, std::string name, std::string source_identity) {
        if (uuid.empty()) {
            tc_log_error("[gui-native-ui-asset] cannot declare an empty UUID");
            return {};
        }
        auto metadata = std::make_shared<UiDocumentAsset>(std::move(uuid), std::move(name), std::move(source_identity));
        return TcUiDocumentAsset(register_asset(*asset_registry(), std::move(metadata), true));
    }

    TcUiDocumentAsset TcUiDocumentAsset::declare_source(std::string uuid,
                                                        std::string name,
                                                        std::string source_identity,
                                                        const std::string& source) {
        const std::string diagnostic_source = source_identity;
        try {
            return TcUiDocumentAsset(register_asset(
                *asset_registry(),
                build_source_asset(std::move(uuid), std::move(name), std::move(source_identity), source, 1),
                true));
        } catch (const std::exception& error) {
            tc_log_error("[gui-native-ui-asset] failed to declare source asset '%s': %s",
                         diagnostic_source.c_str(),
                         error.what());
            return {};
        }
    }

    TcUiDocumentAsset TcUiDocumentAsset::declare_compiled_json(const std::string& compiled_json,
                                                               const std::string& expected_uuid) {
        try {
            return TcUiDocumentAsset(
                register_asset(*asset_registry(), build_compiled_asset(compiled_json, expected_uuid), true));
        } catch (const std::exception& error) {
            tc_log_error("[gui-native-ui-asset] failed to declare compiled asset: %s", error.what());
            return {};
        }
    }

    std::string TcUiDocumentAsset::compile_source_json(
        std::string uuid, std::string name, std::string source_identity, const std::string& source, int indent) {
        return build_source_asset(std::move(uuid), std::move(name), std::move(source_identity), source, 1)
            ->compiled_json(indent);
    }

    TcUiDocumentAsset TcUiDocumentAsset::from_uuid(const std::string& uuid) {
        auto& registry = *asset_registry();
        std::lock_guard lock(registry.mutex);
        const auto found = registry.uuids.find(uuid);
        if (found == registry.uuids.end()) {
            return {};
        }
        const AssetSlot& slot = registry.slots[found->second];
        return TcUiDocumentAsset(UiDocumentAssetHandle{found->second, slot.generation});
    }

    void TcUiDocumentAsset::clear_registry_for_tests() {
        auto& registry = *asset_registry();
        std::vector<std::shared_ptr<const UiDocumentAssetLease::CompiledLoader>> retired;
        std::lock_guard lock(registry.mutex);
        registry.uuids.clear();
        for (AssetSlot& slot : registry.slots) {
            if (slot.loader)
                retired.push_back(std::move(slot.loader));
            reset_slot_locked(slot);
        }
    }

    UiDocumentAssetLease::UiDocumentAssetLease(std::shared_ptr<UiDocumentAssetRegistry> registry,
                                             UiDocumentAssetHandle handle)
        : registry_(std::move(registry)), handle_(handle) {}

    UiDocumentAssetLease::~UiDocumentAssetLease() {
        release();
    }

    UiDocumentAssetLease::UiDocumentAssetLease(UiDocumentAssetLease&& other) noexcept
        : registry_(std::move(other.registry_)), handle_(std::exchange(other.handle_, {})) {}

    UiDocumentAssetLease& UiDocumentAssetLease::operator=(UiDocumentAssetLease&& other) noexcept {
        if (this != &other) {
            release();
            registry_ = std::move(other.registry_);
            handle_ = std::exchange(other.handle_, {});
        }
        return *this;
    }

    bool UiDocumentAssetLease::valid() const {
        if (!registry_) {
            return false;
        }
        std::lock_guard lock(registry_->mutex);
        return resolve_slot_locked(*registry_, handle_) != nullptr;
    }

    UiDocumentAssetLease
    UiDocumentAssetLease::acquire_deferred(std::string uuid, std::string name, CompiledLoader loader) {
        if (uuid.empty() || !loader) {
            tc_log_error("[gui-native-ui-asset] deferred registration requires a UUID and a loader");
            return {};
        }
        try {
            auto registry = asset_registry();
            auto metadata = std::make_shared<UiDocumentAsset>(std::move(uuid), std::move(name), std::string{});
            const auto handle = register_asset(
                *registry, std::move(metadata), false, std::make_shared<const CompiledLoader>(std::move(loader)));
            return UiDocumentAssetLease(std::move(registry), handle);
        } catch (const std::exception& error) {
            tc_log_error("[gui-native-ui-asset] failed to acquire deferred asset: %s", error.what());
            return {};
        }
    }

    UiDocumentAssetLease UiDocumentAssetLease::acquire_compiled_json(const std::string& compiled_json,
                                                                    const std::string& expected_uuid) {
        try {
            auto registry = asset_registry();
            const auto handle = register_asset(*registry, build_compiled_asset(compiled_json, expected_uuid), false);
            return UiDocumentAssetLease(std::move(registry), handle);
        } catch (const std::exception& error) {
            tc_log_error("[gui-native-ui-asset] failed to acquire compiled asset: %s", error.what());
            return {};
        }
    }

    void UiDocumentAssetLease::release() {
        if (!registry_ || handle_.generation == 0) {
            return;
        }
        // Destroy any captured provider state only after releasing the registry lock.
        std::shared_ptr<const CompiledLoader> retired;
        std::lock_guard lock(registry_->mutex);
        if (auto* slot = resolve_slot_locked(*registry_, handle_)) {
            if (--slot->leases == 0) {
                retired = std::move(slot->loader);
                const auto previous = std::move(slot->leased_recipe);
                retire_unowned_slot_locked(*registry_, *slot, previous->uuid());
            }
        }
        handle_ = {};
    }

} // namespace termin::gui_native
