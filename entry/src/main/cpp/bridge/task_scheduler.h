#ifndef CODEREADER_BRIDGE_TASK_SCHEDULER_H
#define CODEREADER_BRIDGE_TASK_SCHEDULER_H

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace codereader::bridge {

struct ProgressEvent {
    std::string task_id;
    std::string phase; // SCANNING | COPYING | EXTRACTING | DONE | CANCELLED | ERROR
    uint64_t files_done = 0;
    uint64_t files_total = 0;
    uint64_t bytes_done = 0;
    uint64_t bytes_total = 0;
    std::string current_file;

    std::string ToJson() const;
};

using ProgressCallback = std::function<void(const ProgressEvent&)>;
using CancelToken = std::shared_ptr<std::atomic<bool>>;

class CancellationRegistry {
public:
    CancelToken Register(const std::string& task_id);
    bool Cancel(const std::string& task_id);
    void Unregister(const std::string& task_id, const CancelToken& expected_token = nullptr);
    bool IsCancelled(const std::string& task_id) const;

private:
    mutable std::mutex mu_;
    std::unordered_map<std::string, CancelToken> tokens_;
};

// Dual-queue priority thread pool:
// - Interactive queue (2 worker threads): listDirectoryZeroExclusion, readPreviewTextReadOnly
// - Background queue (2 worker threads): startDirectoryCopyToSandbox, startZipExtractToSandbox
class TaskScheduler {
public:
    static TaskScheduler& Instance();

    TaskScheduler(size_t interactive_threads = 2, size_t background_threads = 2);
    ~TaskScheduler();

    TaskScheduler(const TaskScheduler&) = delete;
    TaskScheduler& operator=(const TaskScheduler&) = delete;

    void SubmitInteractive(std::function<void()> task);
    void SubmitBackground(std::function<void()> task);

    CancellationRegistry& CancelRegistry() { return cancel_registry_; }

private:
    struct QueuePool {
        std::mutex mu;
        std::condition_variable cv;
        std::deque<std::function<void()>> queue;
        bool stop = false;
        std::vector<std::thread> workers;

        void Start(size_t num_threads);
        void Submit(std::function<void()> task);
        void Shutdown();
    };

    QueuePool interactive_pool_;
    QueuePool background_pool_;
    CancellationRegistry cancel_registry_;
};

} // namespace codereader::bridge

#endif // CODEREADER_BRIDGE_TASK_SCHEDULER_H
