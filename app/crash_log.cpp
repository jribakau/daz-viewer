#include "app/crash_log.hpp"

#include <nvutils/logger.hpp>

#include <windows.h>  // WIN32_LEAN_AND_MEAN and NOMINMAX are the build's

#include <cstdint>
#include <cstdio>

namespace fv::app {

namespace {
// The frames of a crash's stack the log lists: far past where it happened, the frames are the threads'
// own (the worker's loop, the system's)
constexpr int kMostFrames = 32;

// `address` as a module and an offset in it ("figure_viewer.exe+0x1a2b3c"), into `out`
void whereIs(uint64_t address, char (&out)[MAX_PATH + 32]) {
  HMODULE module = nullptr;
  if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                         reinterpret_cast<LPCWSTR>(address), &module)) {
    std::snprintf(out, sizeof(out), "0x%llx", static_cast<unsigned long long>(address));
    return;
  }
  wchar_t path[MAX_PATH] = {};
  GetModuleFileNameW(module, path, MAX_PATH);
  const wchar_t* name = path;
  for(const wchar_t* c = path; *c; ++c)
    if(*c == L'\\' || *c == L'/')
      name = c + 1;
  std::snprintf(out, sizeof(out), "%ls+0x%llx", name,
                static_cast<unsigned long long>(address - reinterpret_cast<uint64_t>(module)));
}

LONG WINAPI onCrash(EXCEPTION_POINTERS* info) {
  char where[MAX_PATH + 32];
  whereIs(reinterpret_cast<uint64_t>(info->ExceptionRecord->ExceptionAddress), where);
  LOGE("Crash: exception 0x%08lx at %s on thread %lu\n", info->ExceptionRecord->ExceptionCode, where, GetCurrentThreadId());
  if(info->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && info->ExceptionRecord->NumberParameters >= 2)
    LOGE("Crash: %s address 0x%llx\n", info->ExceptionRecord->ExceptionInformation[0] == 1 ? "writing" : "reading",
         static_cast<unsigned long long>(info->ExceptionRecord->ExceptionInformation[1]));
  // its stack, unwound from where it happened by each function's unwind data (x64's)
  CONTEXT context = *info->ContextRecord;
  for(int frame = 0; frame < kMostFrames && context.Rip != 0; ++frame) {
    whereIs(context.Rip, where);
    LOGE("Crash:   %s\n", where);
    DWORD64                 imageBase = 0;
    const PRUNTIME_FUNCTION function  = RtlLookupFunctionEntry(context.Rip, &imageBase, nullptr);
    if(!function) {
      // a leaf function's: its return address on the top of its stack
      context.Rip = *reinterpret_cast<const DWORD64*>(context.Rsp);
      context.Rsp += sizeof(DWORD64);
      continue;
    }
    void*   handlerData = nullptr;
    DWORD64 established = 0;
    RtlVirtualUnwind(UNW_FLAG_NHANDLER, imageBase, context.Rip, function, &context, &handlerData, &established, nullptr);
  }
  return EXCEPTION_CONTINUE_SEARCH;  // the process goes as it would have
}
}  // namespace

void logCrashes() {
  SetUnhandledExceptionFilter(onCrash);
}

}  // namespace fv::app
