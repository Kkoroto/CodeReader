#ifndef CODEREADER_RENDER_TYPOGRAPHY_LRU_CACHE_H
#define CODEREADER_RENDER_TYPOGRAPHY_LRU_CACHE_H

#include <cstddef>
#include <cstdint>
#include <functional>
#include <list>
#include <unordered_map>
#include <utility>

namespace codereader::render {

template <typename Value>
struct DefaultLruDeleter {
    void operator()(Value&) const {}
};

// Generic O(1) LRU cache defaulting to 256 entries, with hit/miss counters and predicate invalidation.
template <
    typename Key,
    typename Value,
    typename KeyHash = std::hash<Key>,
    typename Deleter = DefaultLruDeleter<Value>>
class LruCache256 {
public:
    explicit LruCache256(size_t capacity = 256, Deleter deleter = Deleter())
        : capacity_(capacity > 0 ? capacity : 1), deleter_(std::move(deleter)) {}

    ~LruCache256() {
        Clear();
    }

    LruCache256(const LruCache256&) = delete;
    LruCache256& operator=(const LruCache256&) = delete;

    Value* Get(const Key& key) {
        auto it = map_.find(key);
        if (it == map_.end()) {
            misses_++;
            return nullptr;
        }
        hits_++;
        lru_list_.splice(lru_list_.begin(), lru_list_, it->second);
        return &it->second->value;
    }

    Value* Put(const Key& key, Value value) {
        auto it = map_.find(key);
        if (it != map_.end()) {
            deleter_(it->second->value);
            it->second->value = std::move(value);
            lru_list_.splice(lru_list_.begin(), lru_list_, it->second);
            return &it->second->value;
        }
        if (lru_list_.size() >= capacity_) {
            auto& victim = lru_list_.back();
            map_.erase(victim.key);
            deleter_(victim.value);
            lru_list_.pop_back();
        }
        lru_list_.push_front(Entry{key, std::move(value)});
        map_[key] = lru_list_.begin();
        return &lru_list_.front().value;
    }

    template <typename Pred>
    size_t EraseIf(Pred&& pred) {
        size_t removed = 0;
        for (auto it = lru_list_.begin(); it != lru_list_.end();) {
            if (pred(it->key)) {
                map_.erase(it->key);
                deleter_(it->value);
                it = lru_list_.erase(it);
                removed++;
            } else {
                ++it;
            }
        }
        return removed;
    }

    void Clear() {
        for (auto& entry : lru_list_) {
            deleter_(entry.value);
        }
        map_.clear();
        lru_list_.clear();
    }

    size_t Size() const { return lru_list_.size(); }
    size_t Capacity() const { return capacity_; }
    uint64_t HitCount() const { return hits_; }
    uint64_t MissCount() const { return misses_; }

    void ResetStats() {
        hits_ = 0;
        misses_ = 0;
    }

private:
    struct Entry {
        Key key;
        Value value;
    };

    using ListIt = typename std::list<Entry>::iterator;

    size_t capacity_;
    Deleter deleter_;
    std::list<Entry> lru_list_;
    std::unordered_map<Key, ListIt, KeyHash> map_;
    uint64_t hits_ = 0;
    uint64_t misses_ = 0;
};

} // namespace codereader::render

#endif // CODEREADER_RENDER_TYPOGRAPHY_LRU_CACHE_H
