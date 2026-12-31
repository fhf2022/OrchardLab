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
#include <fcntl.h>
#include <string>

#include "native_session.h"
#include "phone_status.h"
#include "macos/panel.h"

namespace {
using Clock = std::chrono::steady_clock;
// Only N-API completion and surface callbacks touch the last verified frame.
std::unique_ptr<GuestFrame> latest;

struct Job {
    napi_async_work work{};
    napi_deferred deferred{};
    enum class Kind { Check, Sum, Hello, Session, Ipa, Share } kind = Kind::Check;
    int fd = -1;
    ~Job() { if (fd >= 0) close(fd); }
    int action = 0;
    char guestName[17]{};
    std::unique_ptr<GuestFrame> frame;
    char operands[2][5]{};
    int result = -2;
    std::string output;
    std::string shareArgument;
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
    if (job.kind == Job::Kind::Share) {
        job.output = orchard::shareFiles(job.action, job.fd, job.shareArgument);
        return;
    }
    if (job.kind == Job::Kind::Ipa) {
        job.output = orchard::importIpa(job.fd);
        return;
    }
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
    if (job->kind == Job::Kind::Hello || job->kind == Job::Kind::Session ||
        job->kind == Job::Kind::Ipa || job->kind == Job::Kind::Share) {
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
        napi_get_value_int32(env, value, &job->action) != napi_ok || job->action < 1 || job->action > 6) {
        napi_throw_type_error(env, nullptr, "Unknown phone action");
        return nullptr;
    }
    job->kind = Job::Kind::Session;
    return queueJob(env, std::move(job));
}

napi_value importIpa(napi_env env, napi_callback_info info)
{
    auto job = std::make_unique<Job>();
    size_t count = 1;
    int32_t source = -1;
    napi_value value{};
    if (napi_get_cb_info(env, info, &count, &value, nullptr, nullptr) != napi_ok || count != 1 ||
        napi_get_value_int32(env, value, &source) != napi_ok || source < 0 ||
        (job->fd = fcntl(source, F_DUPFD_CLOEXEC, 3)) < 0) {
        napi_throw_type_error(env, nullptr, "No IPA file selected");
        return nullptr;
    }
    job->kind = Job::Kind::Ipa;
    return queueJob(env, std::move(job));
}

napi_value shareFiles(napi_env env, napi_callback_info info)
{
    auto job = std::make_unique<Job>();
    napi_value args[3]{};
    size_t count = 3, length = 0;
    int32_t action = -1, source = -1;
    if (napi_get_cb_info(env, info, &count, args, nullptr, nullptr) != napi_ok || count != 3 ||
        napi_get_value_int32(env, args[0], &action) != napi_ok || action < 0 || action > 6 ||
        napi_get_value_int32(env, args[1], &source) != napi_ok ||
        napi_get_value_string_utf8(env, args[2], nullptr, 0, &length) != napi_ok || length > 16384 + 256) {
        napi_throw_type_error(env, nullptr, "Invalid file request");
        return nullptr;
    }
    job->shareArgument.resize(length + 1);
    size_t written = 0;
    if (napi_get_value_string_utf8(env, args[2], job->shareArgument.data(), length + 1, &written) != napi_ok ||
        written != length || memchr(job->shareArgument.data(), 0, length) != nullptr ||
        ((action == 1 || action == 2) && (source < 0 || (job->fd = fcntl(source, F_DUPFD_CLOEXEC, 3)) < 0))) {
        napi_throw_type_error(env, nullptr, "Invalid document or name");
        return nullptr;
    }
    job->shareArgument.resize(written);
    job->kind = Job::Kind::Share;
    job->action = action;
    return queueJob(env, std::move(job));
}

napi_value graphicsAvailable(napi_env env, napi_callback_info)
{
    napi_value value{};
    napi_get_boolean(env, orchard::graphicsAvailable(), &value);
    return value;
}

napi_value ipaStatus(napi_env env, napi_callback_info)
{
    napi_value value{};
    const auto text = orchard::ipaStatus();
    napi_create_string_utf8(env, text.data(), text.size(), &value);
    return value;
}

napi_value radioStatus(napi_env env, napi_callback_info info)
{
    napi_value args[2]{}, result{};
    size_t count = 2;
    uint32_t first = 0, second = 0;
    if (napi_get_cb_info(env, info, &count, args, nullptr, nullptr) != napi_ok || count != 2 ||
        napi_get_value_uint32(env, args[0], &first) != napi_ok ||
        napi_get_value_uint32(env, args[1], &second) != napi_ok) return nullptr;
    orchard::status::publishRadio(first, second);
    napi_get_undefined(env, &result);
    return result;
}

napi_value wifiStatus(napi_env env, napi_callback_info info)
{
    napi_value args[8]{}, result{};
    size_t count = 8;
    int32_t state = -1, level = -1;
    orchard::status::Wifi wifi;
    uint32_t* fields[] = {&wifi.frequency, &wifi.speed, &wifi.address, &wifi.mask, &wifi.gateway};
    if (napi_get_cb_info(env, info, &count, args, nullptr, nullptr) != napi_ok || count != 8 ||
        napi_get_value_int32(env, args[7], &level) != napi_ok ||
        napi_get_value_int32(env, args[0], &state) != napi_ok ||
        napi_get_value_int32(env, args[1], &wifi.rssi) != napi_ok) return nullptr;
    for (unsigned i = 0; i < 5; ++i)
        if (napi_get_value_uint32(env, args[i + 2], fields[i]) != napi_ok) return nullptr;
    wifi.state(state);
    orchard::status::publishWifi(wifi, level);
    napi_get_undefined(env, &result);
    return result;
}

napi_value phoneStatus(napi_env env, napi_callback_info info)
{
    napi_value a[8]{}, result{};
    size_t count = 8, length = 0;
    char zone[128]{};
    orchard::status::Battery gauge;
    int32_t* fields[] = {&gauge.percent, &gauge.state, &gauge.plugged, &gauge.present,
                         &gauge.temperature, &gauge.millivolts, &gauge.milliamps};
    if (napi_get_cb_info(env, info, &count, a, nullptr, nullptr) != napi_ok || count != 8 ||
        napi_get_value_string_utf8(env, a[0], nullptr, 0, &length) != napi_ok || length >= sizeof(zone) ||
        napi_get_value_string_utf8(env, a[0], zone, sizeof(zone), &length) != napi_ok ||
        strlen(zone) != length) return nullptr;
    for (unsigned i = 0; i < 7; ++i)
        if (napi_get_value_int32(env, a[i+1], fields[i]) != napi_ok) return nullptr;
    orchard::status::publish(zone, gauge);
    napi_get_undefined(env, &result);
    return result;
}

napi_value panelState(napi_env env, napi_callback_info)
{
    napi_value obj{};
    napi_create_object(env, &obj);
    honguo::panel::status(env, obj);
    napi_value fault{};
    napi_create_uint32(env, orchard::appFault(), &fault);
    napi_set_named_property(env, obj, "appFault", fault);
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
        {"radioStatus", nullptr, radioStatus, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"wifiStatus", nullptr, wifiStatus, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"phoneStatus", nullptr, phoneStatus, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"panelState", nullptr, panelState, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"panelSurface", nullptr, honguo::panel::surface, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"panelEvent", nullptr, honguo::panel::event, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"panelForeground", nullptr, honguo::panel::foreground, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"session", nullptr, session, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"importIpa", nullptr, importIpa, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"graphicsAvailable", nullptr, graphicsAvailable, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"shareFiles", nullptr, shareFiles, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"ipaStatus", nullptr, ipaStatus, nullptr, nullptr, nullptr, napi_default, nullptr},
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
