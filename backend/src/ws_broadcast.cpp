#include "ws_broadcast.h"
#include <cstdio>

void WsBroadcast::add_connection(uint64_t conn_id, void* ws_ptr) {
    std::lock_guard<std::mutex> lock(mutex_);
    connections_[conn_id] = ws_ptr;
}

void WsBroadcast::remove_connection(uint64_t conn_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    connections_.erase(conn_id);
}

void WsBroadcast::broadcast(const std::string& topic, const std::string& payload) {
    std::lock_guard<std::mutex> lock(mutex_);
    (void)topic;
    (void)payload;
}

size_t WsBroadcast::connection_count() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return connections_.size();
}
