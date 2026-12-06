// nrhook: start a target suspended, inject hook.dll, resume.
// usage: nrhook <hook.dll> <target.exe> [args...]
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <string.h>

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc < 3) { printf("usage: nrhook <hook.dll> <target.exe> [args...]\n"); return 2; }
    const char *dll = argv[1];
    char cmd[4096] = { 0 };
    for (int i = 2; i < argc; i++) {
        if (i > 2) strcat_s(cmd, sizeof(cmd), " ");
        strcat_s(cmd, sizeof(cmd), "\"");
        strcat_s(cmd, sizeof(cmd), argv[i]);
        strcat_s(cmd, sizeof(cmd), "\"");
    }
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    if (!CreateProcessA(NULL, cmd, NULL, NULL, TRUE, CREATE_SUSPENDED, NULL, NULL, &si, &pi)) {
        printf("CreateProcess failed %lu\n", GetLastError()); return 1;
    }
    size_t len = strlen(dll) + 1;
    void *mem = VirtualAllocEx(pi.hProcess, NULL, len, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!mem) { printf("VirtualAllocEx failed\n"); return 1; }
    WriteProcessMemory(pi.hProcess, mem, dll, len, NULL);
    FARPROC load = GetProcAddress(GetModuleHandleA("kernel32.dll"), "LoadLibraryA");
    HANDLE th = CreateRemoteThread(pi.hProcess, NULL, 0, (LPTHREAD_START_ROUTINE)load, mem, 0, NULL);
    if (!th) { printf("CreateRemoteThread failed %lu\n", GetLastError()); return 1; }
    WaitForSingleObject(th, 10000);
    DWORD rc = 0;
    GetExitCodeThread(th, &rc);
    printf("injected, LoadLibrary result=%p err=%lu\n", (void *)(ULONG_PTR)rc, GetLastError());
    ResumeThread(pi.hThread);
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 0;
    GetExitCodeProcess(pi.hProcess, &code);
    printf("target exited %lu\n", code);
    return 0;
}
