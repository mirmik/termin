#include "runtime_package_ui.hpp"

#include "runtime_package_manifest.hpp"

#include <stdexcept>
#include <utility>

namespace termin::runtime::detail {

    PackageUiDocuments::PackageUiDocuments(std::shared_ptr<RuntimePackageReader> reader)
        : reader_(std::move(reader)) {
        if (!reader_)
            throw std::invalid_argument("package UI documents require a reader");
    }

    void PackageUiDocuments::declare(const nos::trent& entry) {
        const auto uuid = string_field(entry, "uuid");
        const auto path = string_field(entry, "path");
        if (uuid.empty() || uuid.find('\0') != std::string::npos || path.empty())
            throw std::runtime_error("ui_document resource requires a UUID and a path");
        auto lease = gui_native::UiDocumentAssetLease::acquire_deferred(
            uuid, string_field(entry, "name", uuid), [reader = reader_, path] { return read_text_file(*reader, path); });
        if (!lease.valid())
            throw std::runtime_error("cannot declare native UI document '" + uuid + "' from " + path);
        documents_.push_back(std::move(lease));
    }

} // namespace termin::runtime::detail
