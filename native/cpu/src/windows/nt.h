// The little of Windows that is there before any library is loaded.
#pragma once
#include <cstddef>
#include <cstdint>

#define WIN32_NO_STATUS
#include <windows.h>
#undef WIN32_NO_STATUS
#include <ntstatus.h>
#include <winternl.h>

extern "C" {
NTSYSAPI NTSTATUS NTAPI NtAllocateVirtualMemory(HANDLE, void**, ULONG_PTR, SIZE_T*, ULONG, ULONG);
NTSYSAPI NTSTATUS NTAPI NtAllocateVirtualMemoryEx(HANDLE, void**, SIZE_T*, ULONG, ULONG, void*, ULONG);
NTSYSAPI NTSTATUS NTAPI NtFreeVirtualMemory(HANDLE, void**, SIZE_T*, ULONG);
NTSYSAPI NTSTATUS NTAPI NtProtectVirtualMemory(HANDLE, void**, SIZE_T*, ULONG, ULONG*);
NTSYSAPI NTSTATUS NTAPI NtQueryVirtualMemory(HANDLE, const void*, int, void*, SIZE_T, SIZE_T*);
NTSYSAPI NTSTATUS NTAPI NtContinue(CONTEXT*, BOOLEAN);
NTSYSAPI NTSTATUS NTAPI NtRaiseException(EXCEPTION_RECORD*, CONTEXT*, BOOL);
NTSYSAPI NTSTATUS NTAPI NtTerminateProcess(HANDLE, NTSTATUS);
NTSYSAPI NTSTATUS NTAPI RtlQueryEnvironmentVariable_U(void*, UNICODE_STRING*, UNICODE_STRING*);
NTSYSAPI BOOLEAN NTAPI RtlDllShutdownInProgress(void);
NTSYSAPI NTSTATUS NTAPI RtlWaitOnAddress(const void*, const void*, SIZE_T, const LARGE_INTEGER*);
NTSYSAPI void NTAPI RtlWakeAddressSingle(const void*);
NTSYSAPI void NTAPI RtlWakeAddressAll(const void*);
NTSYSAPI NTSTATUS NTAPI RtlWow64GetThreadContext(HANDLE, WOW64_CONTEXT*);
NTSYSAPI NTSTATUS NTAPI RtlWow64SetThreadContext(HANDLE, const WOW64_CONTEXT*);
NTSYSAPI NTSTATUS NTAPI LdrGetDllHandle(const WCHAR*, ULONG*, const UNICODE_STRING*, HMODULE*);
NTSYSAPI NTSTATUS NTAPI LdrGetProcedureAddress(HMODULE, const ANSI_STRING*, ULONG, void**);
NTSYSAPI NTSTATUS NTAPI NtOpenThread(HANDLE*, ACCESS_MASK, const OBJECT_ATTRIBUTES*, const void*);
NTSYSAPI NTSTATUS NTAPI NtGetNextThread(HANDLE, HANDLE, ACCESS_MASK, ULONG, ULONG, HANDLE*);
NTSYSAPI NTSTATUS NTAPI NtYieldExecution();
NTSYSAPI NTSTATUS NTAPI NtCreateThreadEx(HANDLE*, ACCESS_MASK, const OBJECT_ATTRIBUTES*, HANDLE, ULONG (WINAPI*)(void*), void*, ULONG, ULONG_PTR, SIZE_T, SIZE_T, void*);
NTSYSAPI NTSTATUS NTAPI NtTerminateThread(HANDLE, NTSTATUS);
NTSYSAPI NTSTATUS NTAPI NtSuspendThread(HANDLE, ULONG*);
NTSYSAPI NTSTATUS NTAPI NtResumeThread(HANDLE, ULONG*);
NTSYSAPI NTSTATUS NTAPI NtGetContextThread(HANDLE, CONTEXT*);
NTSYSAPI NTSTATUS NTAPI NtReadFile(HANDLE, HANDLE, void*, void*, IO_STATUS_BLOCK*, void*, ULONG, LARGE_INTEGER*, ULONG*);
NTSYSAPI NTSTATUS NTAPI NtWriteFile(HANDLE, HANDLE, void*, void*, IO_STATUS_BLOCK*, const void*, ULONG, LARGE_INTEGER*, ULONG*);
NTSYSAPI int __cdecl __wine_dbg_output(const char*);
}

namespace cpu::nt {

const HANDLE PROCESS = reinterpret_cast<HANDLE>(-1), THREAD = reinterpret_cast<HANDLE>(-2);

// Slots of the thread that belong to the layer for 32-bit programs, and the last of them, which it
// leaves to us. The one behind it is given to the first 64-bit library that asks for a slot.
constexpr int SLOT_CPU = 1, SLOT_INFO = 10, SLOT_OWN = 18;
inline uint8_t* thread() { return reinterpret_cast<uint8_t*>(NtCurrentTeb()); }
inline void*& slot(int number) { return reinterpret_cast<void**>(thread() + 0x1480)[number]; }

inline uint32_t processors() { return *reinterpret_cast<uint32_t*>(*reinterpret_cast<uint8_t**>(thread() + 0x60) + 0xB8); }

// The start of a file, by its full name for Windows' own functions: how many bytes there were.
size_t readFile(const WCHAR* name, void* to, size_t size);
// Adds something at the end of a file. A new one starts with that number.
void addToFile(const WCHAR* name, uint32_t kind, const void* what, size_t size);
// Makes a folder where there is none yet.
void makeFolder(const WCHAR* name);
// Whether a variable of the environment is set to something else than 0.
bool isSet(const WCHAR* name, bool otherwise);
void say(const char* words, uint64_t number);

}  // namespace cpu::nt
