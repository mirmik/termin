#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <tc_value.h>
#include <termin/gui_native/export.h>
#include <termin/gui_native/uiscript.hpp>

namespace termin::gui_native {

    namespace detail {
        struct UiDocumentAssetRegistry;
    }

    inline constexpr std::uint32_t UI_DOCUMENT_ASSET_SCHEMA_VERSION = 1;

    struct UiDocumentAssetHandle {
        std::uint32_t index = UINT32_MAX;
        std::uint32_t generation = 0;

        bool valid() const;
        friend bool operator==(UiDocumentAssetHandle left, UiDocumentAssetHandle right) = default;
    };

    class TERMIN_GUI_NATIVE_API UiDocumentAsset {
    public:
        UiDocumentAsset(std::string uuid, std::string name, std::string source_identity);
        UiDocumentAsset(std::string uuid,
                        std::string name,
                        std::string source_identity,
                        std::uint64_t revision,
                        UiScriptDescription description);

        const std::string& uuid() const {
            return uuid_;
        }
        const std::string& name() const {
            return name_;
        }
        const std::string& source_identity() const {
            return source_identity_;
        }
        std::uint64_t revision() const {
            return revision_;
        }
        const UiScriptDescription& description() const {
            return description_.value();
        }
        const std::vector<std::string>& type_dependencies() const {
            return description().type_dependencies;
        }
        std::string compiled_json(int indent = 2) const;

    private:
        std::string uuid_;
        std::string name_;
        std::string source_identity_;
        std::uint64_t revision_ = 0;
        std::optional<UiScriptDescription> description_;
    };

    // Generation-safe reference into the process native UI asset registry.
    class TERMIN_GUI_NATIVE_API TcUiDocumentAsset {
    public:
        TcUiDocumentAsset() = default;
        explicit TcUiDocumentAsset(UiDocumentAssetHandle handle)
            : handle_(handle) {}

        UiDocumentAssetHandle handle() const {
            return handle_;
        }
        bool valid() const;
        bool is_valid() const {
            return valid();
        }
        bool is_loaded() const;
        // Request the compiled recipe from its lease or the process resource loader.
        std::shared_ptr<const UiDocumentAsset> resolve() const;
        std::string uuid() const;
        std::string name() const;
        std::string source_identity() const;
        std::uint64_t revision() const;
        tc_value serialize_to_value() const;
        void deserialize_from(const tc_value* data, void* context = nullptr);

        LoadedUiScript instantiate(TcDocument document = {}) const;
        LoadedUiScript reload_instance(LoadedUiScript& loaded) const;
        bool reload_source(const std::string& source);
        bool remove();

        static TcUiDocumentAsset declare(std::string uuid, std::string name = {}, std::string source_identity = {});
        static TcUiDocumentAsset
        declare_source(std::string uuid, std::string name, std::string source_identity, const std::string& source);
        static TcUiDocumentAsset declare_compiled_json(const std::string& compiled_json,
                                                       const std::string& expected_uuid = {});
        static std::string compile_source_json(
            std::string uuid, std::string name, std::string source_identity, const std::string& source, int indent = 2);
        static TcUiDocumentAsset from_uuid(const std::string& uuid);
        static void clear_registry_for_tests();

    private:
        std::shared_ptr<const UiDocumentAsset> metadata() const;
        UiDocumentAssetHandle handle_;
    };

    // Keeps a UI declaration and its compiled recipe alive for one package.
    class TERMIN_GUI_NATIVE_API UiDocumentAssetLease {
    public:
        UiDocumentAssetLease() = default;
        ~UiDocumentAssetLease();
        UiDocumentAssetLease(UiDocumentAssetLease&& other) noexcept;
        UiDocumentAssetLease& operator=(UiDocumentAssetLease&& other) noexcept;
        UiDocumentAssetLease(const UiDocumentAssetLease&) = delete;
        UiDocumentAssetLease& operator=(const UiDocumentAssetLease&) = delete;

        bool valid() const;
        using CompiledLoader = std::function<std::string()>;
        // Metadata is immediately available. Resolve reads and validates the
        // recipe on demand, or earlier when an overlapping lease needs comparison.
        static UiDocumentAssetLease acquire_deferred(std::string uuid, std::string name, CompiledLoader loader);
        static UiDocumentAssetLease acquire_compiled_json(const std::string& compiled_json,
                                                          const std::string& expected_uuid);

    private:
        UiDocumentAssetLease(std::shared_ptr<detail::UiDocumentAssetRegistry> registry,
                             UiDocumentAssetHandle handle);
        void release();

        std::shared_ptr<detail::UiDocumentAssetRegistry> registry_;
        UiDocumentAssetHandle handle_;
    };

} // namespace termin::gui_native
