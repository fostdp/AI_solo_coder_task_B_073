#pragma once

#include <string>
#include <vector>
#include <mutex>
#include <map>

class WsBroadcast {
public:
    WsBroadcast() = default;
    ~WsBroadcast() = default;

    void add_connection(uint64_t conn_id, void* ws_ptr);
    void remove_connection(uint64_t conn_id);
    void broadcast(const std::string& topic, const std::string& payload);
    size_t connection_count() const;

private:
    mutable std::mutex mutex_;
    std::map<uint64_t, void*> connections_;
};
