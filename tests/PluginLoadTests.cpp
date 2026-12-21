#include <windows.h>

#include <iostream>

#include "apiPlugin.h"

namespace {

// A player that offers no services at all, which is how the plugin sees
// anything older than AIMP 5.40: there is no version service to ask.
struct UnknownPlayer final : IAIMPCore {
    HRESULT WINAPI QueryInterface(REFIID, void** object) override { *object = nullptr; return E_NOINTERFACE; }
    ULONG WINAPI AddRef() override { return 1; }
    ULONG WINAPI Release() override { return 1; }
    HRESULT WINAPI CreateObject(CONSTIID, void**) override { return E_NOTIMPL; }
    HRESULT WINAPI GetPath(int, IAIMPString**) override { return E_NOTIMPL; }
    HRESULT WINAPI RegisterExtension(CONSTIID, IUnknown*) override { return E_NOTIMPL; }
    HRESULT WINAPI RegisterService(IUnknown*) override { return E_NOTIMPL; }
    HRESULT WINAPI UnregisterExtension(IUnknown*) override { return E_NOTIMPL; }
};

} // namespace

int wmain(int argc, wchar_t* argv[]) {
    if (argc != 2) {
        std::cerr << "Usage: aimp_subsonic_load_tests.exe <absolute path to plugin DLL>\n";
        return 1;
    }

    HMODULE plugin = LoadLibraryW(argv[1]);
    if (!plugin) {
        const DWORD error = GetLastError();
        std::cerr << "Could not load plugin DLL. Windows error: " << error << '\n';
        return 1;
    }

    using GetHeader = HRESULT(WINAPI*)(IAIMPPlugin**);
    const auto getHeader = reinterpret_cast<GetHeader>(GetProcAddress(plugin, "AIMPPluginGetHeader"));
    if (!getHeader) {
        std::cerr << "Plugin does not export AIMPPluginGetHeader.\n";
        return 1;
    }

    IAIMPPlugin* header = nullptr;
    UnknownPlayer player;
    if (FAILED(getHeader(&header)) || !header) {
        std::cerr << "AIMPPluginGetHeader failed.\n";
        return 1;
    }
    const bool refused = FAILED(header->Initialize(&player));
    header->Finalize(); // must be harmless after a refused Initialize
    header->Release();
    FreeLibrary(plugin);
    if (!refused) {
        std::cerr << "Plugin did not refuse a player older than AIMP 5.40.\n";
        return 1;
    }

    return 0;
}
