#pragma once

#include <cstdint>
#include <future>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "common.h"

class SparePartsLinker {
public:
    using AsyncSpareResult = std::future<std::vector<SparePart>>;

    SparePartsLinker();
    ~SparePartsLinker() = default;

    void initialize(const std::vector<SparePart>& parts);

    std::vector<SparePart> query_spare_parts(uint8_t fault_type) const;
    std::vector<SparePart> query_spare_parts_with_fallback(uint8_t fault_type) const;
    AsyncSpareResult query_spare_parts_async(uint8_t fault_type) const;

    void add_manual_spare_part(const SparePart& part);
    void set_inventory_online(bool online);
    bool is_inventory_online() const;
    void clear_cache();

    std::vector<SparePart> get_all_spares() const;

private:
    std::vector<SparePart> query_spare_parts_unlocked(uint8_t fault_type) const;

    std::vector<SparePart> spare_parts_;
    mutable std::vector<SparePart> cached_spares_;
    std::vector<SparePart> manual_spares_;
    mutable std::mutex linker_mutex_;
    bool inventory_online_ = true;
    mutable bool cache_valid_ = false;
};
