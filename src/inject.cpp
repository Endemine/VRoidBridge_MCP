// inject.exe - laedt eine DLL in einen laufenden Prozess (x64)
#include <windows.h>
#include <stdio.h>
#include <string>

int wmain(int argc, wchar_t** argv)
{
	if (argc < 3) {
		wprintf(L"Usage: inject.exe <pid> <dll>\n");
		return 1;
	}
	DWORD pid = (DWORD)_wtoi(argv[1]);
	const wchar_t* dll = argv[2];

	HANDLE h = OpenProcess(PROCESS_ALL_ACCESS, FALSE, pid);
	if (!h) { wprintf(L"OpenProcess failed: %lu\n", GetLastError()); return 2; }

	size_t bytes = (wcslen(dll) + 1) * sizeof(wchar_t);
	void* remote = VirtualAllocEx(h, nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
	if (!remote) { wprintf(L"VirtualAllocEx failed: %lu\n", GetLastError()); CloseHandle(h); return 3; }
	if (!WriteProcessMemory(h, remote, dll, bytes, nullptr)) {
		wprintf(L"WriteProcessMemory failed: %lu\n", GetLastError());
		VirtualFreeEx(h, remote, 0, MEM_RELEASE); CloseHandle(h); return 4;
	}

	HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
	FARPROC loadlib = GetProcAddress(k32, "LoadLibraryW");
	HANDLE t = CreateRemoteThread(h, nullptr, 0, (LPTHREAD_START_ROUTINE)loadlib, remote, 0, nullptr);
	if (!t) {
		wprintf(L"CreateRemoteThread failed: %lu\n", GetLastError());
		VirtualFreeEx(h, remote, 0, MEM_RELEASE); CloseHandle(h); return 5;
	}
	WaitForSingleObject(t, 10000);
	DWORD exitCode = 0;
	GetExitCodeThread(t, &exitCode);
	wprintf(L"Injected. Remote LoadLibraryW returned %p\n", (void*)(uintptr_t)exitCode);
	CloseHandle(t);
	VirtualFreeEx(h, remote, 0, MEM_RELEASE);
	CloseHandle(h);
	return 0;
}
