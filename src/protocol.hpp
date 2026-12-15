// Line-based protocol parser and command executor. No socket code here, so it
// can be unit tested without a network.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace kvnet {

constexpr std::size_t kMaxLine = 4096;  // longest accepted request line

class Store {
public:
    // max_keys is the limit at which the least recently used key is evicted on
    // the next write. Zero means no limit and no eviction, which is the
    // default and leaves behavior exactly as it was before eviction existed.
    explicit Store(std::size_t max_keys = 0) : max_keys_(max_keys) {}

    // Each entry holds a pointer to its own key inside data_, so a copied
    // Store would point into the original. Copying is not needed here, so it
    // is disabled rather than written carefully.
    Store(const Store&) = delete;
    Store& operator=(const Store&) = delete;

    // Executes one request line (without the trailing newline) and returns
    // the reply, including its trailing "\r\n".
    std::string execute(const std::string& line);

    std::size_t size() const { return data_.size(); }
    std::size_t evicted() const { return evicted_; }
    std::size_t max_keys() const { return max_keys_; }

    // The stored keys from most to least recently used. Used by the tests to
    // check ordering directly instead of inferring it from what got evicted.
    std::vector<std::string> lru_order() const;

private:
    // An intrusive doubly linked list node: the links live in the stored
    // entry itself rather than in separate list nodes, so there is one
    // allocation per key and every list operation is a few pointer writes.
    // unordered_map keeps pointers and references to its elements valid
    // across rehashing, which is what makes Entry* and key safe to hold.
    struct Entry {
        std::string value;
        Entry* older = nullptr;            // toward the least recently used end
        Entry* newer = nullptr;            // toward the most recently used end
        const std::string* key = nullptr;  // this entry's key inside data_
    };

    void detach(Entry* e);
    void push_newest(Entry* e);
    void touch(Entry* e);
    void evict_oldest();
    Entry* lookup(const std::string& key);  // null if absent, counts as use if present
    void assign(const std::string& key, std::string value);

    std::unordered_map<std::string, Entry> data_;
    Entry* newest_ = nullptr;
    Entry* oldest_ = nullptr;
    std::size_t max_keys_ = 0;
    std::size_t evicted_ = 0;
};

}  // namespace kvnet
