// SPDX-License-Identifier: GPL-3.0-or-later
#include "WindowsShell.h"

#include "AppSettings.h"

#include <QDir>
#include <QWindow>

#include <qt_windows.h>
#include <propsys.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <string>

namespace {

const wchar_t kAppId[] = L"Salvor.Salvor";

// The AppUserModel property keys from propkey.h, written out here so no GUID library
// is needed.
constexpr GUID kAppUserModel = {0x9F4C2855, 0x9F79, 0x4B39, {0xA8, 0xD0, 0xE1, 0xD4, 0x2D, 0xE1, 0xD5, 0xF3}};
const PROPERTYKEY kRelaunchCommand = {kAppUserModel, 2};
const PROPERTYKEY kRelaunchIconResource = {kAppUserModel, 3};
const PROPERTYKEY kRelaunchDisplayNameResource = {kAppUserModel, 4};
const PROPERTYKEY kId = {kAppUserModel, 5};

void setText(IPropertyStore *store, const PROPERTYKEY &key, const QString &value)
{
    std::wstring text = value.toStdWString();
    PROPVARIANT variant;
    PropVariantInit(&variant);
    variant.vt = VT_LPWSTR;
    variant.pwszVal = text.data();
    store->SetValue(key, variant);
}

} // namespace

namespace WindowsShell {

void setAppId()
{
    SetCurrentProcessExplicitAppUserModelID(kAppId);
}

void setRelaunch(QWindow *window)
{
    if (!window || !AppSettings::underLauncher())
        return;
    IPropertyStore *store = nullptr;
    if (FAILED(SHGetPropertyStoreForWindow(reinterpret_cast<HWND>(window->winId()), IID_PPV_ARGS(&store))))
        return;
    const QString launcher = QDir::toNativeSeparators(QDir(AppSettings::installRoot()).filePath(QStringLiteral("salvor.exe")));
    setText(store, kId, QString::fromWCharArray(kAppId));
    setText(store, kRelaunchCommand, QLatin1Char('"') + launcher + QLatin1Char('"'));
    setText(store, kRelaunchDisplayNameResource, QStringLiteral("Salvor"));
    setText(store, kRelaunchIconResource, launcher + QStringLiteral(",0"));
    store->Commit();
    store->Release();
}

} // namespace WindowsShell
