#include "platform/system_share.h"

#include <QClipboard>
#include <QDesktopServices>
#include <QDir>
#include <QGuiApplication>
#include <QMimeData>
#include <QProcess>
#include <QWindow>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <shobjidl_core.h>
#include <winrt/Windows.ApplicationModel.DataTransfer.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Storage.h>

namespace cutpro::app {

namespace {

namespace wdt = winrt::Windows::ApplicationModel::DataTransfer;
namespace wst = winrt::Windows::Storage;

class WindowsShare final : public SystemShare {
public:
    ~WindowsShare() override { forget(); }

    [[nodiscard]] bool canShare() const override {
        try {
            return wdt::DataTransferManager::IsSupported();
        } catch (const winrt::hresult_error&) {
            return false;
        }
    }

    bool share(const QString& filePath, const QString& title) override {
        const auto windows = QGuiApplication::topLevelWindows();
        QWindow* window = QGuiApplication::focusWindow();
        if (window == nullptr && !windows.isEmpty()) window = windows.front();
        if (window == nullptr) return false;
        while (window->transientParent() != nullptr) window = window->transientParent();
        const HWND handle = reinterpret_cast<HWND>(window->winId());
        try {
            forget();
            const auto interop = winrt::get_activation_factory<wdt::DataTransferManager, IDataTransferManagerInterop>();
            winrt::check_hresult(interop->GetForWindow(handle, winrt::guid_of<wdt::DataTransferManager>(), winrt::put_abi(manager_)));
            const winrt::hstring path{QDir::toNativeSeparators(filePath).toStdWString()};
            const winrt::hstring name{title.toStdWString()};
            token_ = manager_.DataRequested([path, name](const wdt::DataTransferManager&, const wdt::DataRequestedEventArgs& args) {
                const wdt::DataRequest request = args.Request();
                request.Data().Properties().Title(name);
                // The file is looked up in the background, so the window does not wait for it
                const auto deferral = request.GetDeferral();
                wst::StorageFile::GetFileFromPathAsync(path).Completed(
                    [request, deferral](const auto& found, winrt::Windows::Foundation::AsyncStatus status) {
                        try {
                            if (status == winrt::Windows::Foundation::AsyncStatus::Completed) {
                                request.Data().SetStorageItems(winrt::single_threaded_vector<wst::IStorageItem>({found.GetResults()}));
                            } else {
                                request.FailWithDisplayText(L"The file is no longer there");
                            }
                        } catch (const winrt::hresult_error&) {
                            // The share window was closed in the meantime
                        }
                        deferral.Complete();
                    });
            });
            winrt::check_hresult(interop->ShowShareUIForWindow(handle));
            return true;
        } catch (const winrt::hresult_error&) {
            return false;
        }
    }

    bool showInFolder(const QString& filePath) override {
        QProcess explorer;
        explorer.setProgram(QStringLiteral("explorer.exe"));
        explorer.setNativeArguments(QStringLiteral("/select,\"%1\"").arg(QDir::toNativeSeparators(filePath)));
        return explorer.startDetached();
    }

    bool openPage(const QUrl& url) override { return QDesktopServices::openUrl(url); }

    bool copyFile(const QString& filePath) override {
        auto* data = new QMimeData;
        data->setUrls({QUrl::fromLocalFile(filePath)});
        QGuiApplication::clipboard()->setMimeData(data); // Takes `data`
        return true;
    }

private:
    void forget() noexcept {
        if (manager_ != nullptr) {
            try {
                manager_.DataRequested(token_);
            } catch (const winrt::hresult_error&) {
            }
            manager_ = nullptr;
        }
    }

    wdt::DataTransferManager manager_{nullptr};
    winrt::event_token token_{};
};

} // namespace

std::unique_ptr<SystemShare> createSystemShare() {
    return std::make_unique<WindowsShare>();
}

} // namespace cutpro::app
