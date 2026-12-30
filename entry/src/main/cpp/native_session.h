// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <string>
namespace orchard {
std::string nativeTrial(int mode, bool* success = nullptr, bool lean = false);
std::string nativeLayout();
std::string runPhone(int action);
std::string sessionStatus();
void requestStop();
}
