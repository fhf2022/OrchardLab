// SPDX-License-Identifier: GPL-3.0-or-later
extern "C" int OrchardPrepare(int, int, const char*);
extern "C" int OrchardShare(int, int, const char *, char *, int);
extern "C" __attribute__((visibility("default"))) int RunOrchardShare(
    int action, int fd, const char *argument, char *reply, int capacity)
{
    return OrchardShare(action, fd, argument, reply, capacity);
}
extern "C" __attribute__((visibility("default"))) int RunOrchardPrepare(int mode, int input, const char* zone)
{
    return OrchardPrepare(mode, input, zone);
}
