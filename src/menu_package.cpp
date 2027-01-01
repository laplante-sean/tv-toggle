#include "menu_package.h"

#include "app.h"
#include "config.h"

#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <wincrypt.h>

#include <winrt/Windows.ApplicationModel.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Management.Deployment.h>

#include <optional>
#include <span>

using namespace winrt::Windows::Management::Deployment;
using winrt::Windows::Foundation::Uri;

namespace {

constexpr wchar_t kPackageName[] = L"TvToggle.ContextMenu";
constexpr wchar_t kPublisher[] = L"CN=TV Toggle (self-signed)";
constexpr wchar_t kStore[] = L"TrustedPeople";  // trusted for app packages only, not for websites or drivers

std::span<const BYTE> Resource(int id) {
    HRSRC r = FindResourceW(nullptr, MAKEINTRESOURCEW(id), RT_RCDATA);
    if (!r) return {};
    return {(const BYTE*)LockResource(LoadResource(nullptr, r)), SizeofResource(nullptr, r)};
}

struct Cert {
    PCCERT_CONTEXT c;
    ~Cert() { if (c) CertFreeCertificateContext(c); }
};

Cert OurCertificate() {
    auto der = Resource(IDR_CERTIFICATE);
    return {CertCreateCertificateContext(X509_ASN_ENCODING, der.data(), (DWORD)der.size())};
}

HCERTSTORE OpenStore(DWORD flags) {
    return CertOpenStore(CERT_STORE_PROV_SYSTEM_W, 0, 0, CERT_SYSTEM_STORE_LOCAL_MACHINE | CERT_STORE_OPEN_EXISTING_FLAG | flags, kStore);
}

bool IsTrusted() {
    HCERTSTORE store = OpenStore(CERT_STORE_READONLY_FLAG);
    if (!store) return false;
    Cert ours = OurCertificate();
    PCCERT_CONTEXT found = ours.c ? CertFindCertificateInStore(store, X509_ASN_ENCODING, 0, CERT_FIND_EXISTING, ours.c, nullptr) : nullptr;
    if (found) CertFreeCertificateContext(found);
    CertCloseStore(store, 0);
    return found != nullptr;
}

// Each release is signed with its own certificate, so after an update the trusted one may be older.
bool IsAnyTrusted() {
    HCERTSTORE store = OpenStore(CERT_STORE_READONLY_FLAG);
    if (!store) return false;
    PCCERT_CONTEXT found = CertFindCertificateInStore(store, X509_ASN_ENCODING, 0, CERT_FIND_SUBJECT_STR_W, kPublisher + 3, nullptr);
    if (found) CertFreeCertificateContext(found);
    CertCloseStore(store, 0);
    return found != nullptr;
}

// Runs this program as administrator with one argument and waits for it.
std::wstring RunElevated(HWND owner, const wchar_t* argument) {
    wchar_t exe[1024];
    GetModuleFileNameW(nullptr, exe, 1024);
    SHELLEXECUTEINFOW info{sizeof(info)};
    info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
    info.hwnd = owner;
    info.lpVerb = L"runas";
    info.lpFile = exe;
    info.lpParameters = argument;
    if (!ShellExecuteExW(&info)) {
        if (GetLastError() == ERROR_CANCELLED) return L"Administrator permission wasn't given.";
        return L"Couldn't ask for administrator permission (error " + std::to_wstring(GetLastError()) + L").";
    }
    WaitForSingleObject(info.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(info.hProcess, &code);
    CloseHandle(info.hProcess);
    return code ? L"Windows didn't accept the certificate change (error " + std::to_wstring(code) + L")." : L"";
}

std::optional<winrt::Windows::ApplicationModel::Package> FindPackage(const PackageManager& manager) {
    for (auto&& p : manager.FindPackagesForUser(L"", kPackageName, kPublisher)) return p;
    return std::nullopt;
}

std::wstring Describe(const winrt::hresult_error& e) {
    wchar_t code[16];
    swprintf_s(code, L"0x%08X", (unsigned)e.code());
    return std::wstring(e.message()) + L" (" + code + L")";
}

template <class Operation>
std::wstring Finish(const Operation& operation) {
    auto result = operation.get();
    if (result.IsRegistered() || SUCCEEDED(result.ExtendedErrorCode())) return {};
    return Describe(winrt::hresult_error(result.ExtendedErrorCode(), result.ErrorText()));
}

// The package is stored inside the .exe; Windows wants it as a file while installing.
struct TempPackage {
    std::wstring path;
    TempPackage() {
        wchar_t folder[MAX_PATH], file[MAX_PATH];
        GetTempPathW(MAX_PATH, folder);
        swprintf_s(file, L"%sTvToggle-%lu.msix", folder, GetCurrentProcessId());
        auto data = Resource(IDR_PACKAGE);
        HANDLE f = CreateFileW(file, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY, nullptr);
        if (f == INVALID_HANDLE_VALUE) return;
        DWORD written = 0;
        if (WriteFile(f, data.data(), (DWORD)data.size(), &written, nullptr) && written == data.size()) path = file;
        CloseHandle(f);
    }
    ~TempPackage() { if (!path.empty()) DeleteFileW(path.c_str()); }
};

Uri FileUri(const std::wstring& path) {
    wchar_t url[2048];
    DWORD size = 2048;
    winrt::check_hresult(UrlCreateFromPathW(path.c_str(), url, &size, 0));
    return Uri(url);
}

}  // namespace

MenuState GetMenuState() try {
    PackageManager manager;
    auto package = FindPackage(manager);
    if (!package) return MenuState::Absent;
    std::wstring folder(package->EffectiveExternalPath());
    while (!folder.empty() && folder.back() == L'\\') folder.pop_back();
    return _wcsicmp(folder.c_str(), ProgramFolder().c_str()) ? MenuState::OtherFolder : MenuState::Present;
} catch (const winrt::hresult_error&) {
    return MenuState::Absent;
}

std::wstring AddMenu(HWND owner) try {
    std::wstring folder = ProgramFolder();
    if (GetFileAttributesW((folder + L"\\TvToggleMenu.dll").c_str()) == INVALID_FILE_ATTRIBUTES)
        return L"TvToggleMenu.dll is missing. Keep it in the same folder as TvToggle.exe.";

    if (!IsTrusted())
        if (auto problem = RunElevated(owner, L"--trust"); !problem.empty()) return problem;

    PackageManager manager;
    if (auto old = FindPackage(manager))  // registered from another folder, or by an older build
        if (auto problem = Finish(manager.RemovePackageAsync(old->Id().FullName())); !problem.empty()) return problem;

    TempPackage package;
    if (package.path.empty()) return L"Couldn't write a temporary file.";
    AddPackageOptions options;
    options.ExternalLocationUri(FileUri(folder));
    if (auto problem = Finish(manager.AddPackageByUriAsync(FileUri(package.path), options)); !problem.empty()) return problem;
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return {};
} catch (const winrt::hresult_error& e) {
    return Describe(e);
}

std::wstring RemoveMenu(HWND owner) try {
    PackageManager manager;
    if (auto package = FindPackage(manager))
        if (auto problem = Finish(manager.RemovePackageAsync(package->Id().FullName())); !problem.empty()) return problem;
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    if (IsAnyTrusted() && !RunElevated(owner, L"--untrust").empty())
        return L"Removed, but Windows still trusts its certificate. You can delete it in certlm.msc, under Trusted People.";
    return {};
} catch (const winrt::hresult_error& e) {
    return Describe(e);
}

int TrustCertificate(bool trust) {
    HCERTSTORE store = OpenStore(0);
    if (!store) return (int)GetLastError();

    // Forget certificates from earlier builds as well, so that at most one is ever trusted.
    PCCERT_CONTEXT c = nullptr;
    while ((c = CertFindCertificateInStore(store, X509_ASN_ENCODING, 0, CERT_FIND_SUBJECT_STR_W, kPublisher + 3, c)) != nullptr)
        CertDeleteCertificateFromStore(CertDuplicateCertificateContext(c));

    int error = 0;
    if (trust) {
        Cert ours = OurCertificate();
        if (!ours.c || !CertAddCertificateContextToStore(store, ours.c, CERT_STORE_ADD_REPLACE_EXISTING, nullptr)) error = (int)GetLastError();
    }
    CertCloseStore(store, 0);
    return error;
}
