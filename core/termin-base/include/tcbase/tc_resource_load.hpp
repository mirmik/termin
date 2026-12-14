#pragma once
#include <tcbase/tc_resource_load.h>
#include <atomic>
#include <memory>
#include <stdexcept>
#include <string>

namespace tc::load {
    // An executor may dispose of a queued callable without invoking it.
    class Job {
        std::atomic<tc_resource_load_job*> job;
    public:
        explicit Job(tc_resource_load_job* ptr) : job(ptr) {}
        ~Job() { cancel(); }
        void cancel() {
            if (auto* ptr = job.exchange(nullptr))
                tc_resource_load_cancel(ptr);
        }
        void run() {
            if (auto* ptr = job.exchange(nullptr))
                tc_resource_load_run(ptr);
        }
    };

    // Language wrappers can outlive prepare. Own the path, never a borrowed ticket.
    struct Path {
        std::string uuid;
        std::unique_ptr<Path> parent;
        tc_resource_load_context value;
        std::atomic<bool> active{true};

        explicit Path(const tc_resource_load_context& src)
            : uuid(src.uuid), parent(src.parent ? std::make_unique<Path>(*src.parent) : nullptr),
              value{src.store, src.handle, uuid.c_str(), src.expected_version, parent ? &parent->value : nullptr, nullptr, src.mode} {}
    };

    class Request {
    protected:
        tc_resource_load_ticket* ticket = nullptr;
        tc_resource_load_result result = TC_LOAD_FAILED;
        bool dependency;
        Request(bool reload, bool deferred, const Path* parent) : dependency(parent != nullptr) {
            if (parent && !parent->active.load())
                throw std::invalid_argument("expired resource load context");
            if (deferred && (parent || reload))
                throw std::invalid_argument("only an independent ensure can be queued");
        }
    public:
        Request(const Request&) = delete;
        ~Request() { tc_resource_load_release(ticket); }
        tc_resource_load_result status() const { return ticket ? tc_resource_load_poll(ticket) : result; }
        tc_resource_load_result wait() const {
            if (dependency && status() == TC_LOAD_PENDING)
                throw std::logic_error("a provider cannot wait for a pending dependency");
            return ticket ? tc_resource_load_wait(ticket) : result;
        }
    };
}
