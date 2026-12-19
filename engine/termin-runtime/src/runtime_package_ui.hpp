#pragma once

#include <memory>
#include <vector>

#include <tcbase/trent/trent.h>
#include <termin/gui_native/ui_document_asset.hpp>
#include <termin/runtime/runtime_package.hpp>

namespace termin::runtime::detail {

    class PackageUiDocuments {
        std::shared_ptr<RuntimePackageReader> reader_;
        std::vector<gui_native::UiDocumentAssetLease> documents_;

    public:
        explicit PackageUiDocuments(std::shared_ptr<RuntimePackageReader> reader);
        void declare(const nos::trent& entry);
    };

} // namespace termin::runtime::detail
