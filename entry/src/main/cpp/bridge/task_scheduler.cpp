#include "bridge/task_scheduler.h"

#include <sstream>

#include "common/json_util.h"

namespace codereader::bridge {

std::string ProgressEvent::ToJson() const {
    std::ostringstream oss;
    oss << "{\"taskId\":" << json::QuoteJsonString(task_id)
        << ",\"phase\":" << json::QuoteJsonString(phase)
        << ",\"filesDone\":" << files_done
        << ",\"filesTotal\":" << files_total
        << ",\"bytesDone\":" << bytes_done
        << ",\"bytesTotal\":" << bytes_total
        << ",\"currentFile\":" << json::QuoteJsonString(current_file)
        << "}";
    return oss.str();
}

CancelToken CancellationRegistry::Register(const std::string& task_id) {
    auto token = std::make_shared<std::atomic<bool>>(false);
    std::lock_guard<std::mutex> lk(mu_);
    tokens_[task_id] = token;
    return token;
}

bool CancellationRegistry::Cancel(const std::string& task_id) {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = tokens_.find(task_id);
    if (it == tokens_.end() || !it->second) {
        return false;
    }
    it->second->store(true, std::memory_order_release);
    return true;
}

void CancellationRegistry::Unregister(const std::string& task_id, const CancelToken& expected_token) {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = tokens_.find(task_id);
    if (it == tokens_.end()) {
        return;
    }
    if (!expected_token || it->second == expected_token) {
        tokens_.erase(it);
    }
}

bool CancellationRegistry::IsCancelled(const std::string& task_id) const {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = tokens_.find(task_id);
    if (it == tokens_.end() || !it->second) {
        return false;
    }
    return it->second->load(std::memory_order_acquire);
}

void TaskScheduler::QueuePool::Start(size_t num_threads) {
    for (size_t i = 0; i < num_threads; ++i) {
        workers.emplace_back([this]() {
            while (true) {
                std::function<void()> task;
                {
                    std::unique_lock<std::mutex> lk(mu);
                    cv.wait(lk, [this]() { return stop || !queue.empty(); });
                    if (stop && queue.empty()) {
                        return;
                    }
                    task = std::move(queue.front());
                    queue.pop_front();
                }
                if (task) {
                    task();
                }
            }
        });
    }
}

void TaskScheduler::QueuePool::Submit(std::function<void()> task) {
    {
        std::lock_guard<std::mutex> lk(mu);
        if (stop) return;
        queue.push_back(std::move(task));
    }
    cv.notify_one();
}

void TaskScheduler::QueuePool::Shutdown() {
    {
        std::lock_guard<std::mutex> lk(mu);
        stop = true;
    }
    cv.notify_all();
    for (auto& t : workers) {
        if (t.joinable()) {
            t.join();
        }
    }
    workers.clear();
}

TaskScheduler& TaskScheduler::Instance() {
    static TaskScheduler instance(2, 2);
    return instance;
}

TaskScheduler::TaskScheduler(size_t interactive_threads, size_t background_threads) {
    interactive_pool_.Start(interactive_threads);
    background_pool_.Start(background_threads);
}

TaskScheduler::~TaskScheduler() {
    interactive_pool_.Shutdown();
    background_pool_.Shutdown();
}

void TaskScheduler::SubmitInteractive(std::function<void()> task) {
    interactive_pool_.Submit(std::move(task));
}

void TaskScheduler::SubmitBackground(std::function<void()> task) {
    background_pool_.Submit(std::move(task));
}

} // namespace codereader::bridge
