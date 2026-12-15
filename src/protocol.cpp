#include "protocol.hpp"

#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <limits>
#include <vector>

namespace kvnet {

namespace {

std::vector<std::string> split(const std::string& line, std::size_t max_parts) {
    std::vector<std::string> parts;
    std::size_t i = 0;
    while (i < line.size()) {
        while (i < line.size() && line[i] == ' ') ++i;
        if (i >= line.size()) break;
        if (parts.size() + 1 == max_parts) {  // last part keeps the rest of the line
            parts.push_back(line.substr(i));
            break;
        }
        std::size_t j = i;
        while (j < line.size() && line[j] != ' ') ++j;
        parts.push_back(line.substr(i, j - i));
        i = j;
    }
    return parts;
}

std::string upper(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

}  // namespace

// Unlinks an entry from the recency list. Safe to call on an entry that is
// already unlinked only if its links are null, which detach leaves them as.
void Store::detach(Entry* e) {
    if (e->newer)
        e->newer->older = e->older;
    else
        newest_ = e->older;
    if (e->older)
        e->older->newer = e->newer;
    else
        oldest_ = e->newer;
    e->newer = nullptr;
    e->older = nullptr;
}

void Store::push_newest(Entry* e) {
    e->older = newest_;
    e->newer = nullptr;
    if (newest_) newest_->newer = e;
    newest_ = e;
    if (!oldest_) oldest_ = e;
}

void Store::touch(Entry* e) {
    if (newest_ == e) return;  // already the most recently used
    detach(e);
    push_newest(e);
}

void Store::evict_oldest() {
    Entry* victim = oldest_;
    if (!victim) return;
    const std::string key = *victim->key;  // copy, the map node is about to go
    detach(victim);
    data_.erase(key);
    ++evicted_;
}

// Returns the entry for key, or null. A present key counts as used, so GET,
// SET and INCR all move it to the most recently used end through this.
Store::Entry* Store::lookup(const std::string& key) {
    auto it = data_.find(key);
    if (it == data_.end()) return nullptr;
    touch(&it->second);
    return &it->second;
}

// Writes a key, evicting the least recently used one first if the store is
// full and this is a new key. Updating an existing key cannot need eviction,
// because the key count does not change.
void Store::assign(const std::string& key, std::string value) {
    auto it = data_.find(key);
    if (it != data_.end()) {
        it->second.value = std::move(value);
        touch(&it->second);
        return;
    }
    if (max_keys_ > 0 && data_.size() >= max_keys_) evict_oldest();
    auto res = data_.try_emplace(key);
    Entry* e = &res.first->second;
    e->value = std::move(value);
    e->key = &res.first->first;
    push_newest(e);
}

std::vector<std::string> Store::lru_order() const {
    std::vector<std::string> keys;
    keys.reserve(data_.size());
    for (const Entry* e = newest_; e != nullptr; e = e->older) keys.push_back(*e->key);
    return keys;
}

std::string Store::execute(const std::string& line) {
    auto p = split(line, 3);
    if (p.empty()) return "-ERR empty command\r\n";
    const std::string cmd = upper(p[0]);

    if (cmd == "PING") return "+PONG\r\n";

    if (cmd == "SET") {
        if (p.size() != 3) return "-ERR usage: SET key value\r\n";
        assign(p[1], p[2]);
        return "+OK\r\n";
    }
    if (cmd == "GET") {
        if (p.size() != 2) return "-ERR usage: GET key\r\n";
        const Entry* e = lookup(p[1]);
        if (!e) return "*-1\r\n";  // distinct from the value -1
        return "$" + e->value + "\r\n";
    }
    if (cmd == "DEL") {
        if (p.size() != 2) return "-ERR usage: DEL key\r\n";
        auto it = data_.find(p[1]);
        if (it == data_.end()) return ":0\r\n";
        detach(&it->second);
        data_.erase(it);
        return ":1\r\n";
    }
    if (cmd == "INCR") {
        if (p.size() != 2) return "-ERR usage: INCR key\r\n";
        long long v = 0;
        Entry* e = lookup(p[1]);
        if (e) {
            errno = 0;
            char* end = nullptr;
            v = std::strtoll(e->value.c_str(), &end, 10);
            if (errno != 0 || end == e->value.c_str() || *end != '\0')
                return "-ERR value is not an integer\r\n";
        }
        if (v == std::numeric_limits<long long>::max())
            return "-ERR value out of range\r\n";  // ++v would overflow
        ++v;
        if (e)
            e->value = std::to_string(v);  // already moved to the front by lookup
        else
            assign(p[1], std::to_string(v));  // a new key, so this may evict
        return ":" + std::to_string(v) + "\r\n";
    }
    if (cmd == "INFO") {
        if (p.size() != 1) return "-ERR usage: INFO\r\n";
        return "+keys=" + std::to_string(data_.size()) + " maxkeys=" +
               std::to_string(max_keys_) + " evicted=" + std::to_string(evicted_) + "\r\n";
    }
    return "-ERR unknown command\r\n";
}

}  // namespace kvnet
