// SPDX-License-Identifier: GPL-3.0-or-later
#include <AbilityKit/native_child_process.h>
#include "display.h"
#include <charconv>
#include <cstring>
#include <hilog/log.h>
#include <napi/native_api.h>
#include <dlfcn.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <chrono>
#include <memory>
#include <string>

#include "native_session.h"
#include "macos/panel.h"

namespace {
using Clock = std::chrono::steady_clock;
// Only N-API completion and surface callbacks touch the last verified frame.
std::unique_ptr<GuestFrame> latest;

struct Job {
    napi_async_work work{};
    napi_deferred deferred{};
    enum class Kind { Check, Sum, Hello, Session } kind = Kind::Check;
    int action = 0;
    char guestName[17]{};
    std::unique_ptr<GuestFrame> frame;
    char operands[2][5]{};
    int result = -2;
    std::string output;
    void add(const std::string& line) {
        OH_LOG_Print(LOG_APP, LOG_INFO, 0x3100, "OrchardLab", "%{public}s", line.c_str());
        output += line + "\n";
    }
};

void* core()
{
    static void* library = dlopen("libikernel.so", RTLD_NOW | RTLD_LOCAL);
    return library;
}

void inspectLocal(Job& job)
{
    using Check = void (*)(void*, void (*)(void*, const char*));
    auto* library = core();
    auto check = library ? reinterpret_cast<Check>(dlsym(library, "OrchardHostCheck")) : nullptr;
    if (!check) {
        job.add("fail|library|load or symbol");
        return;
    }
    check(&job, [](void* data, const char* line) { static_cast<Job*>(data)->add(line); });
}

void execute(napi_env, void* opaque)
{
    auto& job = *static_cast<Job*>(opaque);
    if (job.kind == Job::Kind::Session) {
        job.output = orchard::runPhone(job.action);
        OH_LOG_Print(LOG_APP, LOG_INFO, 0x3100, "OrchardLab", "session|%{public}d|%{public}s", job.action, job.output.c_str());
        return;
    }
    if (job.kind == Job::Kind::Hello) {
        using Hello = bool (*)(const char*, char*, size_t);
        auto* library = core();
        auto run = library ? reinterpret_cast<Hello>(dlsym(library, "OrchardHello")) : nullptr;
        char transcript[193]{};
        if (run && run(job.guestName, transcript, sizeof transcript)) job.output = transcript;
        return;
    }
    if (job.kind == Job::Kind::Sum) {
        using Sum = int (*)(const char*, const char*, GuestFrame*);
        auto* library = core();
        auto sum = library ? reinterpret_cast<Sum>(dlsym(library, "OrchardSum")) : nullptr;
        if (sum) {
            job.frame = std::make_unique<GuestFrame>();
            job.result = sum(job.operands[0], job.operands[1], job.frame.get());
        }
        return;
    }
    job.add("info|start|P28-" + std::to_string(Clock::now().time_since_epoch().count()));
    job.add("info|nativemap|" + orchard::nativeLayout());
    job.add("info|honguo|" + orchard::nativeTrial(false));
    const auto fixture = orchard::nativeTrial(1);
    const auto good = fixture.find("Honguo ikernel exit=42") != std::string::npos;
    job.add(std::string(good ? "ok" : "fail") + "|nativeios|" + fixture);
    using CheckSupport = bool (*)();
    auto supported = reinterpret_cast<CheckSupport>(dlsym(RTLD_DEFAULT, "OH_Ability_IsNativeChildProcessSupported"));
    if (supported) job.add(supported() ? "info|support|true" : "info|support|false");
    int fds[2]{};
    if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, fds) != 0) {
        job.add("fail|socket|errno=" + std::to_string(errno));
        return;
    }
    char key[] = "report";
    char params[] = "probe";
    NativeChildProcess_Fd out{key, fds[1], nullptr};
    NativeChildProcess_Args args{params, {&out}};
    NativeChildProcess_Options options{NCP_ISOLATION_MODE_NORMAL, 0};
    int32_t pid = -1;
    const auto rc = OH_Ability_StartNativeChildProcess("libikernel.so:OrchardProbe", args, options, &pid);
    close(fds[1]);
    if (rc != NCP_NO_ERROR || pid <= 0) {
        job.add("fail|child|NCP=" + std::to_string(rc));
        close(fds[0]);
        inspectLocal(job);
        return;
    }
    const auto deadline = Clock::now() + std::chrono::seconds(15);
    bool complete = false;
    while (Clock::now() < deadline && job.output.size() < 8192) {
        pollfd pfd{fds[0], POLLIN, 0};
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count();
        if (ms <= 0) break;
        const int ready = poll(&pfd, 1, static_cast<int>(ms));
        if (ready < 0 && errno == EINTR) continue;
        if (ready <= 0) break;
        char message[512];
        const auto n = recv(fds[0], message, sizeof(message), 0);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        std::string line(message, n);
        if (line == "done") { complete = true; break; }
        job.add(line);
    }
    close(fds[0]);
    if (!complete) {
        const bool expired = Clock::now() >= deadline - std::chrono::milliseconds(2);
        if (expired) OH_Ability_KillChildProcess(pid);
        job.add(expired ? "fail|transport|timeout" : "fail|transport|early exit");
    } else {
        job.add("ok|transport|complete");
    }
}

void finish(napi_env env, napi_status status, void* opaque)
{
    std::unique_ptr<Job> job(static_cast<Job*>(opaque));
    napi_value result{};
    if (job->kind == Job::Kind::Hello || job->kind == Job::Kind::Session) {
        if (status != napi_ok) job->output.clear();
        napi_create_string_utf8(env, job->output.c_str(), job->output.size(), &result);
    } else if (job->kind == Job::Kind::Sum) {
        if (status == napi_ok && job->result >= 0) latest = std::move(job->frame);
        else latest.reset();
        napi_create_int32(env, status == napi_ok ? job->result : -2, &result);
    } else {
        if (status != napi_ok) job->add("fail|worker|cancelled");
        job->add("info|end|P28");
        napi_create_string_utf8(env, job->output.c_str(), job->output.size(), &result);
    }
    napi_resolve_deferred(env, job->deferred, result);
    napi_delete_async_work(env, job->work);
}

napi_value queueJob(napi_env env, std::unique_ptr<Job> job)
{
    napi_value promise{}, name{};
    if (napi_create_promise(env, &job->deferred, &promise) != napi_ok ||
        napi_create_string_utf8(env, "orchardProbe", NAPI_AUTO_LENGTH, &name) != napi_ok ||
        napi_create_async_work(env, nullptr, name, execute, finish, job.get(), &job->work) != napi_ok ||
        napi_queue_async_work(env, job->work) != napi_ok) {
        if (job->work) napi_delete_async_work(env, job->work);
        napi_throw_error(env, nullptr, "Unable to start probe");
        return nullptr;
    }
    job.release();
    return promise;
}

napi_value run(napi_env env, napi_callback_info)
{
    return queueJob(env, std::make_unique<Job>());
}

napi_value session(napi_env env, napi_callback_info info)
{
    auto job = std::make_unique<Job>();
    napi_value value{};
    size_t argc = 1;
    if (napi_get_cb_info(env, info, &argc, &value, nullptr, nullptr) != napi_ok || argc != 1 ||
        napi_get_value_int32(env, value, &job->action) != napi_ok || job->action < 1 || job->action > 3) {
        napi_throw_type_error(env, nullptr, "Unknown phone action");
        return nullptr;
    }
    job->kind = Job::Kind::Session;
    return queueJob(env, std::move(job));
}

napi_value panelState(napi_env env, napi_callback_info)
{
    napi_value obj{};
    napi_create_object(env, &obj);
    honguo::panel::status(env, obj);
    return obj;
}

napi_value sessionStatus(napi_env env, napi_callback_info)
{
    napi_value value{};
    const auto text = orchard::sessionStatus();
    napi_create_string_utf8(env, text.data(), text.size(), &value);
    return value;
}

napi_value stop(napi_env env, napi_callback_info)
{
    orchard::requestStop();
    napi_value result{};
    napi_get_undefined(env, &result);
    return result;
}

napi_value sum(napi_env env, napi_callback_info info)
{
    auto job = std::make_unique<Job>();
    job->kind = Job::Kind::Sum;
    napi_value args[2]{};
    size_t count = 2;
    bool valid = napi_get_cb_info(env, info, &count, args, nullptr, nullptr) == napi_ok && count == 2;
    for (size_t i = 0; valid && i < 2; ++i) {
        size_t length = 0, copied = 0;
        auto& operand = job->operands[i];
        valid = napi_get_value_string_utf8(env, args[i], nullptr, 0, &length) == napi_ok &&
            length > 0 && length < sizeof operand &&
            napi_get_value_string_utf8(env, args[i], operand, sizeof operand, &copied) == napi_ok &&
            copied == length;
        for (size_t j = 0; valid && j < copied; ++j)
            valid = operand[j] >= '0' && operand[j] <= '9';
    }
    if (!valid) {
        napi_throw_type_error(env, nullptr, "Expected two decimal strings of one to four digits");
        return nullptr;
    }
    return queueJob(env, std::move(job));
}

napi_value hello(napi_env env, napi_callback_info info)
{
    auto job = std::make_unique<Job>();
    job->kind = Job::Kind::Hello;
    napi_value input{};
    size_t count = 1, length = 0, copied = 0;
    if (napi_get_cb_info(env, info, &count, &input, nullptr, nullptr) != napi_ok || count != 1 ||
        napi_get_value_string_utf8(env, input, nullptr, 0, &length) != napi_ok ||
        !length || length >= sizeof job->guestName ||
        napi_get_value_string_utf8(env, input, job->guestName, sizeof job->guestName, &copied) != napi_ok ||
        copied != length || strlen(job->guestName) != length) {
        napi_throw_type_error(env, nullptr, "Expected a program name of 1 to 16 bytes");
        return nullptr;
    }
    return queueJob(env, std::move(job));
}

uint64_t surfaceId(napi_env env, napi_callback_info info)
{
    char text[32]{};
    napi_value arg{};
    size_t count = 1, length = 0;
    if (napi_get_cb_info(env, info, &count, &arg, nullptr, nullptr) != napi_ok || !count ||
        napi_get_value_string_utf8(env, arg, text, sizeof text, &length) != napi_ok ||
        !length || length > 20) return 0;
    uint64_t id = 0;
    const auto parsed = std::from_chars(text, text + length, id);
    return parsed.ec == std::errc{} && parsed.ptr == text + length ? id : 0;
}
napi_value present(napi_env env, napi_callback_info info)
{
    const auto id = surfaceId(env, info);
    napi_value result{};
    napi_get_boolean(env, id && latest && orchard::display::present(id, *latest), &result);
    return result;
}
napi_value release(napi_env env, napi_callback_info info)
{
    orchard::display::release(surfaceId(env, info));
    napi_value result{};
    napi_get_undefined(env, &result);
    return result;
}

napi_value init(napi_env env, napi_value exports)
{
    napi_property_descriptor methods[] = {
        {"panelState", nullptr, panelState, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"panelSurface", nullptr, honguo::panel::surface, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"panelEvent", nullptr, honguo::panel::event, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"panelForeground", nullptr, honguo::panel::foreground, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"session", nullptr, session, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"sessionStatus", nullptr, sessionStatus, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"stop", nullptr, stop, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"run", nullptr, run, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"hello", nullptr, hello, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"sum", nullptr, sum, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"present", nullptr, present, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"release", nullptr, release, nullptr, nullptr, nullptr, napi_default, nullptr}
    };
    napi_define_properties(env, exports, sizeof methods / sizeof methods[0], methods);
    return exports;
}
napi_module module{1, 0, nullptr, init, "orchard", nullptr, {}};
}
extern "C" __attribute__((constructor)) void RegisterOrchard() { napi_module_register(&module); }
