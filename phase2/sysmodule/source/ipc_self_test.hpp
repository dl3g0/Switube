#pragma once

#include <switch.h>

namespace switube::phase2::ipc_self_test {

Result start();
void reapIfDone();
void stop();

}  // namespace switube::phase2::ipc_self_test
