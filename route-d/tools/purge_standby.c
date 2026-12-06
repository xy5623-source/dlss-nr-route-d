/* purge_standby -- drop the Windows standby (file cache) list so the next read of a
 * 292 MB weights file actually comes off the disk. Needs SeProfileSingleProcessPrivilege,
 * i.e. an elevated process; it says so instead of pretending it worked.
 *
 *   purge_standby           purge standby list
 *   purge_standby status    only print the memory figures
 */
#include <windows.h>
#include <stdio.h>

typedef LONG (NTAPI *pfnNtSetSystemInformation)(ULONG, PVOID, ULONG);
#define SystemMemoryListInformation 0x50
#define MemoryPurgeStandbyList      4

static void mem(const char *tag)
{
    MEMORYSTATUSEX ms; ms.dwLength = sizeof ms;
    GlobalMemoryStatusEx(&ms);
    printf("%-10s total=%llu MB free=%llu MB avail=%llu MB\n", tag,
           ms.ullTotalPhys >> 20, ms.ullAvailPhys >> 20, ms.ullAvailVirtual >> 20);
}

static int enable_priv(void)
{
    HANDLE tok; TOKEN_PRIVILEGES tp; LUID luid;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &tok))
        return 0;
    if (!LookupPrivilegeValueA(NULL, "SeProfileSingleProcessPrivilege", &luid)) { CloseHandle(tok); return 0; }
    tp.PrivilegeCount = 1; tp.Privileges[0].Luid = luid; tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    BOOL ok = AdjustTokenPrivileges(tok, FALSE, &tp, 0, NULL, NULL);
    DWORD err = GetLastError();   /* ERROR_NOT_ALL_ASSIGNED when not elevated */
    CloseHandle(tok);
    return ok && err == ERROR_SUCCESS;
}

int main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    mem("before");
    if (argc > 1 && !strcmp(argv[1], "status")) return 0;
    if (!enable_priv()) {
        printf("no SeProfileSingleProcessPrivilege -- run this elevated\n");
        return 2;
    }
    HMODULE nt = GetModuleHandleA("ntdll.dll");
    pfnNtSetSystemInformation f = (pfnNtSetSystemInformation)(void (*)(void))GetProcAddress(nt, "NtSetSystemInformation");
    if (!f) { printf("NtSetSystemInformation not found\n"); return 3; }
    ULONG cmd = MemoryPurgeStandbyList;
    LONG st = f(SystemMemoryListInformation, &cmd, sizeof cmd);
    printf("purge standby -> status=0x%08lx\n", (unsigned long)st);
    mem("after");
    return st == 0 ? 0 : 4;
}
