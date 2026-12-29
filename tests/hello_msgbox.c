#include <windows.h>

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance,
                   LPSTR lpCmdLine, int nCmdShow)
{
    (void)hInstance; (void)hPrevInstance; (void)lpCmdLine; (void)nCmdShow;
    MessageBoxW(NULL, L"Hello World!", L"Demo", MB_OK | MB_ICONINFORMATION);
    return 0;
}
