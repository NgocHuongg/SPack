#include <windows.h>
#include <stdio.h>
#include <lmcons.h>

int main(void)
{
    char user[UNLEN + 1];
    DWORD n = UNLEN + 1;
    if (!GetUserNameA(user, &n))
        strcpy(user, "(unknown)");
    int screen_w = GetSystemMetrics(SM_CXSCREEN);
    int screen_h = GetSystemMetrics(SM_CYSCREEN);
    ULONGLONG tick = GetTickCount64();
    printf("user=%s screen=%dx%d tick>0=%s\n",
           user, screen_w, screen_h, tick > 0 ? "yes" : "no");
    return 0;
}
