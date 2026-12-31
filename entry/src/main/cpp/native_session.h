// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <string>
namespace orchard {
bool graphicsAvailable();
std::string nativeTrial(int mode, bool* success = nullptr, bool lean = false, int graphics = -1,
                        bool* earlyAbort = nullptr);
std::string nativeLayout();
std::string runPhone(int action);
std::string sessionStatus();
uint32_t appFault();
std::string importIpa(int fd);
std::string shareFiles(int action, int fd, const std::string& argument);
std::string ipaStatus();
void requestStop();
}
