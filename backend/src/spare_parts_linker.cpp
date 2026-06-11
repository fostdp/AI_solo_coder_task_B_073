#include <algorithm>
#include <chrono>
#include <spdlog/spdlog.h>

#include "spare_parts_linker.h"

SparePartsLinker::SparePartsLinker() {}

void SparePartsLinker::initialize(const std::vector<SparePart>& parts) {
    std::lock_guard<std::mutex> lock(linker_mutex_);
    spare_parts_ = parts;
}

std::vector<SparePart> SparePartsLinker::query_spare_parts(uint8_t fault_type) const {
    std::lock_guard<std::mutex> lock(linker_mutex_);
    return query_spare_parts_unlocked(fault_type);
}

std::vector<SparePart> SparePartsLinker::query_spare_parts_unlocked(uint8_t fault_type) const {
    std::vector<SparePart> result;
    for (const auto& sp : spare_parts_) {
        for (uint8_t ft : sp.applicable_fault_types) {
            if (ft == fault_type) {
                result.push_back(sp);
                break;
            }
        }
    }
    return result;
}

std::vector<SparePart> SparePartsLinker::query_spare_parts_with_fallback(uint8_t fault_type) const {
    std::lock_guard<std::mutex> lock(linker_mutex_);
    std::vector<SparePart> result;

    if (inventory_online_) {
        result = query_spare_parts_unlocked(fault_type);
        cached_spares_ = result;
        cache_valid_ = true;
        return result;
    }

    spdlog::get("spare_parts_linker")->warn(
        "Inventory system offline, using cached spare parts for fault type {}", fault_type);

    if (cache_valid_ && !cached_spares_.empty()) {
        for (const auto& sp : cached_spares_) {
            for (uint8_t ft : sp.applicable_fault_types) {
                if (ft == fault_type) {
                    SparePart cached = sp;
                    cached.stock_quantity = -1;
                    result.push_back(cached);
                    break;
                }
            }
        }
    }

    if (!manual_spares_.empty()) {
        for (const auto& sp : manual_spares_) {
            for (uint8_t ft : sp.applicable_fault_types) {
                if (ft == fault_type) {
                    result.push_back(sp);
                    break;
                }
            }
        }
    }

    if (result.empty() && fault_type != 0) {
        SparePart fallback;
        fallback.part_id = "MANUAL-ENTRY-REQUIRED";
        fallback.name = "Manual entry required - inventory offline";
        fallback.spec = "N/A";
        fallback.stock_quantity = -1;
        fallback.min_quantity = 0;
        fallback.unit_price = 0.0f;
        fallback.location = "N/A - verify manually";
        fallback.applicable_fault_types = {fault_type};
        result.push_back(fallback);
    }

    return result;
}

SparePartsLinker::AsyncSpareResult SparePartsLinker::query_spare_parts_async(uint8_t fault_type) const {
    return std::async(std::launch::async, [this, fault_type]() {
        return this->query_spare_parts_with_fallback(fault_type);
    });
}

void SparePartsLinker::add_manual_spare_part(const SparePart& part) {
    std::lock_guard<std::mutex> lock(linker_mutex_);
    manual_spares_.push_back(part);
    spdlog::get("spare_parts_linker")->info(
        "Manual spare part added: {} ({})", part.part_id, part.name);
}

void SparePartsLinker::set_inventory_online(bool online) {
    std::lock_guard<std::mutex> lock(linker_mutex_);
    if (inventory_online_ && !online) {
        cached_spares_ = spare_parts_;
        cache_valid_ = true;
        spdlog::get("spare_parts_linker")->warn(
            "Inventory system going OFFLINE, cached {} spare parts", cached_spares_.size());
    }
    if (!inventory_online_ && online) {
        spdlog::get("spare_parts_linker")->info("Inventory system back ONLINE");
    }
    inventory_online_ = online;
}

bool SparePartsLinker::is_inventory_online() const {
    std::lock_guard<std::mutex> lock(linker_mutex_);
    return inventory_online_;
}

void SparePartsLinker::clear_cache() {
    std::lock_guard<std::mutex> lock(linker_mutex_);
    cached_spares_.clear();
    cache_valid_ = false;
}

std::vector<SparePart> SparePartsLinker::get_all_spares() const {
    std::lock_guard<std::mutex> lock(linker_mutex_);
    return spare_parts_;
}
