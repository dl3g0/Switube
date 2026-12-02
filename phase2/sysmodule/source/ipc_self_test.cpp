#include "ipc_self_test.hpp"

#include "switube/ipc_protocol.h"

#include <atomic>
#include <cstdio>

namespace switube::phase2::ipc_self_test {
namespace {

constexpr const char* ResultPath =
    "sdmc:/config/Switube/background-ready.log";

alignas(0x1000) uint8_t threadStack[0x4000];
Thread thread{};
bool threadActive = false;
std::atomic<bool> threadDone{false};

void writeResult(const char* stage, Result result) {
  uint64_t processId = 0;
  const Result processResult = svcGetProcessId(&processId, CUR_PROCESS_HANDLE);
  if (R_FAILED(processResult)) processId = 0;

  FILE* file = std::fopen(ResultPath, "w");
  if (!file) return;
  std::fprintf(file, "%s %016llX 0x%08X (M%u D%u)\n", stage,
               static_cast<unsigned long long>(processId), result,
               R_MODULE(result), R_DESCRIPTION(result));
  std::fclose(file);
}

void run(void*) {
  Service service{};
  Result result = smGetService(&service, SWITUBE_IPC_SERVICE_NAME);
  if (R_FAILED(result)) {
    writeResult("sm-get", result);
    threadDone.store(true, std::memory_order_release);
    return;
  }

  result = serviceDispatch(&service, SwitubeIpcCommand_Ping);
  serviceClose(&service);
  writeResult(R_SUCCEEDED(result) ? "pass-v043" : "ping-v043", result);
  threadDone.store(true, std::memory_order_release);
}

}  // namespace

Result start() {
  writeResult("pending", 0);
  threadDone.store(false, std::memory_order_release);
  Result result = threadCreate(&thread, run, nullptr, threadStack,
                               sizeof(threadStack), 53, 3);
  if (R_SUCCEEDED(result)) {
    result = threadStart(&thread);
    if (R_SUCCEEDED(result)) {
      threadActive = true;
    } else {
      threadClose(&thread);
    }
  }
  if (R_FAILED(result)) writeResult("thread", result);
  return result;
}

void reapIfDone() {
  if (!threadActive || !threadDone.load(std::memory_order_acquire)) return;
  threadWaitForExit(&thread);
  threadClose(&thread);
  threadActive = false;
}

void stop() {
  if (!threadActive) return;
  threadWaitForExit(&thread);
  threadClose(&thread);
  threadActive = false;
}

}  // namespace switube::phase2::ipc_self_test
