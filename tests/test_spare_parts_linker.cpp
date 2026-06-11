#include <algorithm>
#include <chrono>
#include <cmath>
#include <string>
#include <vector>
#include <thread>
#include <future>

#include <spdlog/spdlog.h>
#include <spdlog/sinks/stdout_color_sinks.h>

#include "test_framework.h"
#include "spare_parts_linker.h"

static void setup_loggers() {
    static bool done = false;
    if (done) return;
    done = true;
    spdlog::set_level(spdlog::level::off);
    spdlog::stdout_color_mt("spare_parts_linker");
}

static SparePartsLinker create_default_linker() {
    SparePartsLinker linker;
    linker.initialize({
        {"SP-BRG-DE-001", "DE Bearing Assembly", "6319-2RS C3", 4, 2, 2850.0f, "Warehouse-A-03", {1, 2, 3}},
        {"SP-BRG-INNER-001", "Inner Race Replacement", "6319-IR", 8, 4, 680.0f, "Warehouse-A-04", {1}},
        {"SP-SEAL-MECH-001", "Mechanical Seal Assembly", "MSEAL-200-DN80", 6, 3, 4200.0f, "Warehouse-B-01", {4}},
        {"SP-LUBRICANT-001", "Bearing Grease", "SKF LGMT2-1KG", 30, 15, 45.0f, "Warehouse-D-01", {1, 2, 3}},
    });
    return linker;
}

TEST(spl_query_inner_race) {
    setup_loggers();
    auto linker = create_default_linker();
    auto parts = linker.query_spare_parts(1);
    ASSERT_FALSE(parts.empty());
    for (const auto& sp : parts) {
        bool applicable = false;
        for (uint8_t ft : sp.applicable_fault_types) {
            if (ft == 1) { applicable = true; break; }
        }
        ASSERT_TRUE(applicable);
    }
}

TEST(spl_query_seal_failure) {
    setup_loggers();
    auto linker = create_default_linker();
    auto parts = linker.query_spare_parts(4);
    ASSERT_FALSE(parts.empty());
    for (const auto& sp : parts) {
        bool applicable = false;
        for (uint8_t ft : sp.applicable_fault_types) {
            if (ft == 4) { applicable = true; break; }
        }
        ASSERT_TRUE(applicable);
    }
}

TEST(spl_query_normal_returns_empty) {
    setup_loggers();
    auto linker = create_default_linker();
    auto parts = linker.query_spare_parts(0);
    ASSERT_TRUE(parts.empty());
}

TEST(spl_fallback_online) {
    setup_loggers();
    auto linker = create_default_linker();
    ASSERT_TRUE(linker.is_inventory_online());
    auto parts = linker.query_spare_parts_with_fallback(1);
    ASSERT_FALSE(parts.empty());
}

TEST(spl_fallback_offline_with_cache) {
    setup_loggers();
    auto linker = create_default_linker();
    auto parts1 = linker.query_spare_parts(1);
    ASSERT_FALSE(parts1.empty());

    linker.set_inventory_online(false);
    ASSERT_FALSE(linker.is_inventory_online());

    auto parts2 = linker.query_spare_parts_with_fallback(1);
    ASSERT_FALSE(parts2.empty());
}

TEST(spl_fallback_offline_no_cache) {
    setup_loggers();
    auto linker = create_default_linker();
    linker.set_inventory_online(false);
    linker.clear_cache();
    auto parts = linker.query_spare_parts_with_fallback(5);
    ASSERT_FALSE(parts.empty());
    ASSERT_EQ(parts[0].part_id, "MANUAL-ENTRY-REQUIRED");
}

TEST(spl_manual_spare_part) {
    setup_loggers();
    auto linker = create_default_linker();
    SparePart manual;
    manual.part_id = "MANUAL-001";
    manual.name = "Custom Part";
    manual.spec = "SPEC-001";
    manual.stock_quantity = 5;
    manual.min_quantity = 2;
    manual.unit_price = 100.0f;
    manual.location = "On-site";
    manual.applicable_fault_types = {5};
    linker.add_manual_spare_part(manual);

    linker.set_inventory_online(false);
    linker.clear_cache();
    auto parts = linker.query_spare_parts_with_fallback(5);
    ASSERT_FALSE(parts.empty());
    bool found = false;
    for (const auto& p : parts) {
        if (p.part_id == "MANUAL-001") { found = true; break; }
    }
    ASSERT_TRUE(found);
}

TEST(spl_async_query) {
    setup_loggers();
    auto linker = create_default_linker();
    auto future = linker.query_spare_parts_async(1);
    ASSERT_TRUE(future.valid());
    auto parts = future.get();
    ASSERT_FALSE(parts.empty());
}

TEST(spl_async_query_offline) {
    setup_loggers();
    auto linker = create_default_linker();
    linker.set_inventory_online(false);
    auto future = linker.query_spare_parts_async(1);
    auto parts = future.get();
    ASSERT_FALSE(parts.empty());
}

TEST(spl_async_query_timing) {
    setup_loggers();
    auto linker = create_default_linker();
    auto start = std::chrono::steady_clock::now();
    auto future = linker.query_spare_parts_async(1);
    auto parts = future.get();
    auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - start).count();
    ASSERT_LT(elapsed, 1000);
    ASSERT_FALSE(parts.empty());
}

TEST(spl_get_all_spares) {
    setup_loggers();
    auto linker = create_default_linker();
    auto all = linker.get_all_spares();
    ASSERT_EQ(all.size(), 4u);
}

TEST(spl_online_offline_transition) {
    setup_loggers();
    auto linker = create_default_linker();
    ASSERT_TRUE(linker.is_inventory_online());

    linker.query_spare_parts(1);

    linker.set_inventory_online(false);
    ASSERT_FALSE(linker.is_inventory_online());

    auto parts = linker.query_spare_parts_with_fallback(1);
    ASSERT_FALSE(parts.empty());

    linker.set_inventory_online(true);
    ASSERT_TRUE(linker.is_inventory_online());
}

TEST(spl_clear_cache) {
    setup_loggers();
    auto linker = create_default_linker();
    linker.query_spare_parts(1);
    linker.clear_cache();
    linker.set_inventory_online(false);
    auto parts = linker.query_spare_parts_with_fallback(1);
    ASSERT_FALSE(parts.empty());
}

TEST(spl_multiple_async_queries) {
    setup_loggers();
    auto linker = create_default_linker();
    std::vector<std::future<std::vector<SparePart>>> futures;
    for (uint8_t ft = 1; ft <= 4; ft++) {
        futures.push_back(linker.query_spare_parts_async(ft));
    }
    for (auto& f : futures) {
        auto parts = f.get();
        ASSERT_FALSE(parts.empty());
    }
}

TEST(spl_thread_safety) {
    setup_loggers();
    auto linker = std::make_shared<SparePartsLinker>();
    linker->initialize({
        {"SP-001", "Part A", "SPEC-A", 10, 5, 100.0f, "WH-01", {1, 2}},
        {"SP-002", "Part B", "SPEC-B", 5, 2, 200.0f, "WH-02", {3, 4}},
    });

    std::vector<std::thread> threads;
    for (int i = 0; i < 8; i++) {
        threads.emplace_back([linker, i]() {
            uint8_t ft = static_cast<uint8_t>((i % 4) + 1);
            auto parts = linker->query_spare_parts(ft);
            (void)parts;
            auto future = linker->query_spare_parts_async(ft);
            auto async_parts = future.get();
            (void)async_parts;
        });
    }
    for (auto& th : threads) th.join();
}
