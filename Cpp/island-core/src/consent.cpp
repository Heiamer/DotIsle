#include "store.h"
#include <bcrypt.h>
#include <array>

namespace island {
static Text digest(std::string_view input) {
    std::array<BYTE,32> bytes{};
    BCRYPT_ALG_HANDLE algorithm{};
    require(BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&algorithm,BCRYPT_SHA256_ALGORITHM,nullptr,0)),L"SHA-256 不可用");
    auto status = BCryptHash(algorithm,nullptr,0,reinterpret_cast<PUCHAR>(const_cast<char*>(input.data())),static_cast<ULONG>(input.size()),bytes.data(),32);
    BCryptCloseAlgorithmProvider(algorithm,0);
    require(BCRYPT_SUCCESS(status),L"SHA-256 计算失败");
    Text hash;
    for (auto byte : bytes) hash += std::format(L"{:02x}",byte);
    return hash;
}

static INT_PTR CALLBACK dialog(HWND hwnd,UINT message,WPARAM key,LPARAM param) {
    if (message==WM_INITDIALOG) {
        SetDlgItemTextW(hwnd,104,reinterpret_cast<const wchar_t*>(param));
        SetTimer(hwnd,1,150,nullptr);
        return TRUE;
    }
    if (message==WM_TIMER) {
        SCROLLINFO scroll{};
        scroll.cbSize = sizeof(scroll);
        scroll.fMask = SIF_PAGE|SIF_RANGE|SIF_POS;
        if (GetScrollInfo(GetDlgItem(hwnd,104),SB_VERT,&scroll) && scroll.nPos+static_cast<int>(scroll.nPage)>scroll.nMax) {
            EnableWindow(GetDlgItem(hwnd,IDOK),TRUE);
            KillTimer(hwnd,1);
        }
        return TRUE;
    }
    if (message==WM_COMMAND && (LOWORD(key)==IDCANCEL || (LOWORD(key)==IDOK && IsWindowEnabled(GetDlgItem(hwnd,IDOK))))) {
        EndDialog(hwnd,LOWORD(key));
        return TRUE;
    }
    return FALSE;
}

bool consent(const Path& data) {
    auto name = data.wstring();
    std::ranges::replace(name,L'/',L'\\');
    CharLowerBuffW(name.data(),static_cast<DWORD>(name.size()));
    auto identity = L"Local.DotIsle.Consent."+digest(winrt::to_string(name));
    Handle mutex(CreateMutexW(nullptr,FALSE,identity.c_str()));
    require(mutex.value!=nullptr,L"无法锁定本机协议记录");
    auto result = WaitForSingleObject(mutex.value,INFINITE);
    require(result==WAIT_OBJECT_0 || result==WAIT_ABANDONED,L"无法锁定本机协议记录");
    struct Unlock { HANDLE handle; ~Unlock() { ReleaseMutex(handle); } } guard{mutex.value};
    auto file = data/L"consent.json";
    if (std::filesystem::exists(file)) {
        try {
            auto previous = Object::Parse(readJson(file));
            if (previous.GetNamedBoolean(L"accepted",false) && previous.GetNamedNumber(L"acceptedAtUnix",0)>0) return true;
        } catch (...) {}
    }
    HMODULE module{};
    require(GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        reinterpret_cast<LPCWSTR>(&dialog),&module)!=FALSE,L"无法定位协议");
    auto resource = FindResourceW(module,MAKEINTRESOURCEW(102),RT_RCDATA);
    require(resource!=nullptr,L"缺少使用声明");
    auto bytes = static_cast<const char*>(LockResource(LoadResource(module,resource)));
    require(bytes!=nullptr,L"缺少使用声明");
    std::string raw(bytes,SizeofResource(module,resource));
    std::erase(raw,'\r');
    Text text;
    for (wchar_t unit : winrt::to_hstring(raw)) {
        if (unit==L'\n') text += L'\r';
        text += unit;
    }
    auto decision = DialogBoxParamW(module,MAKEINTRESOURCEW(103),nullptr,dialog,reinterpret_cast<LPARAM>(text.c_str()));
    require(decision!=-1,L"无法打开使用声明");
    if (decision!=IDOK) return false;
    auto receipt = Object::Parse(LR"({"accepted":true,"appVersion":"5.5.6","revision":"2026-11-17.1"})");
    receipt.SetNamedValue(L"sha256",str(digest(raw)));
    receipt.SetNamedValue(L"acceptedAtUnix",num(static_cast<double>(std::time(nullptr))));
    saveJson(file,receipt);
    return true;
}
}
