// SPDX-License-Identifier: GPL-3.0-or-later
extern "C" int OrchardPrepare(int);
extern "C" __attribute__((visibility("default"))) int RunOrchardPrepare(int probe)
{
    return OrchardPrepare(probe);
}
