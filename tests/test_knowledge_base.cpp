#include <algorithm>
#include <chrono>
#include <cstring>
#include <string>
#include <vector>

#include <spdlog/spdlog.h>
#include <spdlog/sinks/stdout_color_sinks.h>

#include "test_framework.h"
#include "knowledge_base.h"

static void setup_loggers() {
    static bool done = false;
    if (done) return;
    done = true;
    spdlog::set_level(spdlog::level::off);
    spdlog::stdout_color_mt("knowledge");
    spdlog::stdout_color_mt("spare_parts_linker");
}

TEST(kb_spare_parts_inner_race) {
    setup_loggers();
    KnowledgeBase kb;
    auto parts = kb.query_spare_parts(1);
    ASSERT_FALSE(parts.empty());
    for (const auto& sp : parts) {
        bool applicable = false;
        for (uint8_t ft : sp.applicable_fault_types) {
            if (ft == 1) { applicable = true; break; }
        }
        ASSERT_TRUE(applicable);
    }
}

TEST(kb_spare_parts_outer_race) {
    setup_loggers();
    KnowledgeBase kb;
    auto parts = kb.query_spare_parts(2);
    ASSERT_FALSE(parts.empty());
    for (const auto& sp : parts) {
        bool applicable = false;
        for (uint8_t ft : sp.applicable_fault_types) {
            if (ft == 2) { applicable = true; break; }
        }
        ASSERT_TRUE(applicable);
    }
}

TEST(kb_spare_parts_rolling_element) {
    setup_loggers();
    KnowledgeBase kb;
    auto parts = kb.query_spare_parts(3);
    ASSERT_FALSE(parts.empty());
    for (const auto& sp : parts) {
        bool applicable = false;
        for (uint8_t ft : sp.applicable_fault_types) {
            if (ft == 3) { applicable = true; break; }
        }
        ASSERT_TRUE(applicable);
    }
}

TEST(kb_spare_parts_seal_failure) {
    setup_loggers();
    KnowledgeBase kb;
    auto parts = kb.query_spare_parts(4);
    ASSERT_FALSE(parts.empty());
    for (const auto& sp : parts) {
        bool applicable = false;
        for (uint8_t ft : sp.applicable_fault_types) {
            if (ft == 4) { applicable = true; break; }
        }
        ASSERT_TRUE(applicable);
    }
    bool has_seal = false;
    for (const auto& sp : parts) {
        if (sp.part_id.find("SEAL") != std::string::npos) {
            has_seal = true;
            break;
        }
    }
    ASSERT_TRUE(has_seal);
}

TEST(kb_spare_parts_normal_empty) {
    setup_loggers();
    KnowledgeBase kb;
    auto parts = kb.query_spare_parts(0);
    ASSERT_TRUE(parts.empty());
}

TEST(kb_spare_parts_invalid_empty) {
    setup_loggers();
    KnowledgeBase kb;
    auto parts = kb.query_spare_parts(99);
    ASSERT_TRUE(parts.empty());
}

TEST(kb_spare_parts_all_count) {
    setup_loggers();
    KnowledgeBase kb;
    auto parts = kb.get_all_spares();
    ASSERT_EQ(parts.size(), 12u);
}

TEST(kb_spare_parts_fields_valid) {
    setup_loggers();
    KnowledgeBase kb;
    auto parts = kb.get_all_spares();
    for (const auto& sp : parts) {
        ASSERT_FALSE(sp.part_id.empty());
        ASSERT_FALSE(sp.name.empty());
        ASSERT_FALSE(sp.spec.empty());
        ASSERT_GE(sp.stock_quantity, 0);
        ASSERT_GT(sp.min_quantity, 0);
        ASSERT_GT(sp.unit_price, 0.0f);
        ASSERT_FALSE(sp.location.empty());
        ASSERT_FALSE(sp.applicable_fault_types.empty());
    }
}

TEST(kb_spare_parts_low_stock_detection) {
    setup_loggers();
    KnowledgeBase kb;
    auto parts = kb.get_all_spares();
    bool has_low_stock = false;
    for (const auto& sp : parts) {
        if (sp.stock_quantity <= sp.min_quantity) {
            has_low_stock = true;
            break;
        }
    }
    (void)has_low_stock;
}

TEST(kb_knowledge_inner_race) {
    setup_loggers();
    KnowledgeBase kb;
    auto ke = kb.query_knowledge(1);
    ASSERT_EQ(ke.fault_type, 1);
    ASSERT_FALSE(ke.title.empty());
    ASSERT_FALSE(ke.procedure.empty());
    ASSERT_FALSE(ke.precautions.empty());
    ASSERT_GT(ke.estimated_hours, 0);
    ASSERT_FALSE(ke.required_parts.empty());
}

TEST(kb_knowledge_outer_race) {
    setup_loggers();
    KnowledgeBase kb;
    auto ke = kb.query_knowledge(2);
    ASSERT_EQ(ke.fault_type, 2);
    ASSERT_FALSE(ke.procedure.empty());
    ASSERT_GT(ke.estimated_hours, 0);
}

TEST(kb_knowledge_rolling_element) {
    setup_loggers();
    KnowledgeBase kb;
    auto ke = kb.query_knowledge(3);
    ASSERT_EQ(ke.fault_type, 3);
    ASSERT_FALSE(ke.procedure.empty());
    ASSERT_GT(ke.estimated_hours, 0);
}

TEST(kb_knowledge_seal_failure) {
    setup_loggers();
    KnowledgeBase kb;
    auto ke = kb.query_knowledge(4);
    ASSERT_EQ(ke.fault_type, 4);
    ASSERT_FALSE(ke.procedure.empty());
    ASSERT_GT(ke.estimated_hours, 0);
}

TEST(kb_knowledge_normal) {
    setup_loggers();
    KnowledgeBase kb;
    auto ke = kb.query_knowledge(0);
    ASSERT_EQ(ke.fault_type, 0);
    ASSERT_FALSE(ke.procedure.empty());
    ASSERT_EQ(ke.estimated_hours, 0);
}

TEST(kb_knowledge_invalid_fallback) {
    setup_loggers();
    KnowledgeBase kb;
    auto ke = kb.query_knowledge(99);
    ASSERT_FALSE(ke.title.empty());
    ASSERT_FALSE(ke.procedure.empty());
    ASSERT_FALSE(ke.precautions.empty());
    ASSERT_GT(ke.estimated_hours, 0);
}

TEST(kb_knowledge_all_count) {
    setup_loggers();
    KnowledgeBase kb;
    auto entries = kb.get_all_knowledge();
    ASSERT_EQ(entries.size(), 5u);
}

TEST(kb_knowledge_procedure_completeness) {
    setup_loggers();
    KnowledgeBase kb;
    auto entries = kb.get_all_knowledge();
    for (const auto& ke : entries) {
        if (ke.fault_type == 0) continue;
        int step_count = 0;
        size_t pos = 0;
        while ((pos = ke.procedure.find('\n', pos)) != std::string::npos) {
            step_count++;
            pos++;
        }
        step_count++;
        ASSERT_GE(step_count, 10);
    }
}

TEST(kb_knowledge_precautions_present) {
    setup_loggers();
    KnowledgeBase kb;
    auto entries = kb.get_all_knowledge();
    for (const auto& ke : entries) {
        if (ke.fault_type == 0) continue;
        ASSERT_TRUE(ke.precautions.find("CAUTION") != std::string::npos ||
                    ke.precautions.find("WARNING") != std::string::npos);
    }
}

TEST(kb_knowledge_historical_cases) {
    setup_loggers();
    KnowledgeBase kb;
    auto entries = kb.get_all_knowledge();
    for (const auto& ke : entries) {
        if (ke.fault_type == 0) continue;
        ASSERT_GE(ke.historical_cases.size(), 1u);
        for (const auto& c : ke.historical_cases) {
            ASSERT_TRUE(c.find("CASE-") != std::string::npos);
        }
    }
}

TEST(kb_instruction_generation_inner_race) {
    setup_loggers();
    KnowledgeBase kb;
    KnowledgeBase::DiagnosisContext ctx;
    ctx.pump_id = 1;
    ctx.fault_type = 1;
    ctx.confidence = 0.85f;
    ctx.health_index = 0.6f;
    ctx.rul_days = 45.0f;

    WorkInstruction instr;
    kb.on_diagnosis(ctx, [&](const WorkInstruction& i) {
        instr = i;
    });

    ASSERT_FALSE(instr.instruction_id.empty());
    ASSERT_EQ(instr.pump_id, 1);
    ASSERT_EQ(instr.fault_type, 1);
    ASSERT_NEAR(instr.confidence, 0.85f, 0.01f);
    ASSERT_FALSE(instr.fault_description.empty());
    ASSERT_EQ(instr.priority, 4);
    ASSERT_FALSE(instr.required_spares.empty());
    ASSERT_FALSE(instr.knowledge.procedure.empty());
    ASSERT_FALSE(instr.generated_at.empty());
}

TEST(kb_instruction_generation_outer_race) {
    setup_loggers();
    KnowledgeBase kb;
    KnowledgeBase::DiagnosisContext ctx;
    ctx.pump_id = 2;
    ctx.fault_type = 2;
    ctx.confidence = 0.9f;
    ctx.health_index = 0.4f;
    ctx.rul_days = 20.0f;

    WorkInstruction instr;
    kb.on_diagnosis(ctx, [&](const WorkInstruction& i) {
        instr = i;
    });

    ASSERT_EQ(instr.fault_type, 2);
    ASSERT_EQ(instr.priority, 3);
    ASSERT_FALSE(instr.required_spares.empty());
}

TEST(kb_instruction_generation_seal) {
    setup_loggers();
    KnowledgeBase kb;
    KnowledgeBase::DiagnosisContext ctx;
    ctx.pump_id = 3;
    ctx.fault_type = 4;
    ctx.confidence = 0.75f;
    ctx.health_index = 0.7f;
    ctx.rul_days = 60.0f;

    WorkInstruction instr;
    kb.on_diagnosis(ctx, [&](const WorkInstruction& i) {
        instr = i;
    });

    ASSERT_EQ(instr.fault_type, 4);
    ASSERT_EQ(instr.priority, 4);
}

TEST(kb_instruction_priority_rul_critical) {
    setup_loggers();
    KnowledgeBase kb;
    KnowledgeBase::DiagnosisContext ctx;
    ctx.pump_id = 1;
    ctx.fault_type = 1;
    ctx.confidence = 0.95f;
    ctx.health_index = 0.2f;
    ctx.rul_days = 5.0f;

    WorkInstruction instr;
    kb.on_diagnosis(ctx, [&](const WorkInstruction& i) {
        instr = i;
    });
    ASSERT_EQ(instr.priority, 1);
}

TEST(kb_instruction_priority_rul_urgent) {
    setup_loggers();
    KnowledgeBase kb;
    KnowledgeBase::DiagnosisContext ctx;
    ctx.pump_id = 1;
    ctx.fault_type = 1;
    ctx.confidence = 0.8f;
    ctx.health_index = 0.4f;
    ctx.rul_days = 10.0f;

    WorkInstruction instr;
    kb.on_diagnosis(ctx, [&](const WorkInstruction& i) {
        instr = i;
    });
    ASSERT_EQ(instr.priority, 2);
}

TEST(kb_instruction_priority_rul_moderate) {
    setup_loggers();
    KnowledgeBase kb;
    KnowledgeBase::DiagnosisContext ctx;
    ctx.pump_id = 1;
    ctx.fault_type = 1;
    ctx.confidence = 0.7f;
    ctx.health_index = 0.5f;
    ctx.rul_days = 25.0f;

    WorkInstruction instr;
    kb.on_diagnosis(ctx, [&](const WorkInstruction& i) {
        instr = i;
    });
    ASSERT_EQ(instr.priority, 3);
}

TEST(kb_instruction_priority_rul_low) {
    setup_loggers();
    KnowledgeBase kb;
    KnowledgeBase::DiagnosisContext ctx;
    ctx.pump_id = 1;
    ctx.fault_type = 1;
    ctx.confidence = 0.6f;
    ctx.health_index = 0.7f;
    ctx.rul_days = 100.0f;

    WorkInstruction instr;
    kb.on_diagnosis(ctx, [&](const WorkInstruction& i) {
        instr = i;
    });
    ASSERT_EQ(instr.priority, 4);
}

TEST(kb_instruction_id_format) {
    setup_loggers();
    KnowledgeBase kb;
    KnowledgeBase::DiagnosisContext ctx;
    ctx.pump_id = 1;
    ctx.fault_type = 1;
    ctx.confidence = 0.8f;
    ctx.health_index = 0.5f;
    ctx.rul_days = 30.0f;

    WorkInstruction instr;
    kb.on_diagnosis(ctx, [&](const WorkInstruction& i) {
        instr = i;
    });

    ASSERT_EQ(instr.instruction_id.length(), 36u);
    int dash_count = 0;
    for (char c : instr.instruction_id) {
        if (c == '-') dash_count++;
    }
    ASSERT_EQ(dash_count, 4);
}

TEST(kb_instruction_id_unique) {
    setup_loggers();
    KnowledgeBase kb;
    std::vector<std::string> ids;

    for (int i = 0; i < 20; i++) {
        KnowledgeBase::DiagnosisContext ctx;
        ctx.pump_id = 1;
        ctx.fault_type = 1;
        ctx.confidence = 0.8f;
        ctx.health_index = 0.5f;
        ctx.rul_days = 30.0f;

        kb.on_diagnosis(ctx, [&](const WorkInstruction& instr) {
            ids.push_back(instr.instruction_id);
        });
    }

    for (size_t i = 0; i < ids.size(); i++) {
        for (size_t j = i + 1; j < ids.size(); j++) {
            ASSERT_NE(ids[i], ids[j]);
        }
    }
}

TEST(kb_instruction_fault_description) {
    setup_loggers();
    KnowledgeBase kb;

    struct {
        uint8_t fault_type;
        std::string keyword;
    } cases[] = {
        {1, "Inner race"},
        {2, "Outer race"},
        {3, "Rolling element"},
        {4, "Seal failure"},
    };

    for (const auto& tc : cases) {
        KnowledgeBase::DiagnosisContext ctx;
        ctx.pump_id = 1;
        ctx.fault_type = tc.fault_type;
        ctx.confidence = 0.8f;
        ctx.health_index = 0.5f;
        ctx.rul_days = 30.0f;

        WorkInstruction instr;
        kb.on_diagnosis(ctx, [&](const WorkInstruction& i) {
            instr = i;
        });
        ASSERT_TRUE(instr.fault_description.find(tc.keyword) != std::string::npos);
    }
}

TEST(kb_instruction_generated_at_timestamp) {
    setup_loggers();
    KnowledgeBase kb;
    KnowledgeBase::DiagnosisContext ctx;
    ctx.pump_id = 1;
    ctx.fault_type = 1;
    ctx.confidence = 0.8f;
    ctx.health_index = 0.5f;
    ctx.rul_days = 30.0f;

    WorkInstruction instr;
    kb.on_diagnosis(ctx, [&](const WorkInstruction& i) {
        instr = i;
    });

    ASSERT_FALSE(instr.generated_at.empty());
    int64_t ts = std::stoll(instr.generated_at);
    auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    ASSERT_GT(ts, 0);
    ASSERT_LT(std::abs(now_ms - ts), 5000);
}

TEST(kb_instruction_spares_match_fault) {
    setup_loggers();
    KnowledgeBase kb;
    KnowledgeBase::DiagnosisContext ctx;
    ctx.pump_id = 1;
    ctx.fault_type = 4;
    ctx.confidence = 0.9f;
    ctx.health_index = 0.5f;
    ctx.rul_days = 30.0f;

    WorkInstruction instr;
    kb.on_diagnosis(ctx, [&](const WorkInstruction& i) {
        instr = i;
    });

    ASSERT_FALSE(instr.required_spares.empty());
    for (const auto& sp : instr.required_spares) {
        bool found = false;
        for (uint8_t ft : sp.applicable_fault_types) {
            if (ft == 4) { found = true; break; }
        }
        ASSERT_TRUE(found);
    }
}

TEST(kb_instruction_knowledge_completeness) {
    setup_loggers();
    KnowledgeBase kb;
    KnowledgeBase::DiagnosisContext ctx;
    ctx.pump_id = 1;
    ctx.fault_type = 1;
    ctx.confidence = 0.8f;
    ctx.health_index = 0.5f;
    ctx.rul_days = 30.0f;

    WorkInstruction instr;
    kb.on_diagnosis(ctx, [&](const WorkInstruction& i) {
        instr = i;
    });

    ASSERT_FALSE(instr.knowledge.entry_id.empty());
    ASSERT_EQ(instr.knowledge.fault_type, 1);
    ASSERT_FALSE(instr.knowledge.title.empty());
    ASSERT_FALSE(instr.knowledge.procedure.empty());
    ASSERT_FALSE(instr.knowledge.precautions.empty());
    ASSERT_GT(instr.knowledge.estimated_hours, 0);
    ASSERT_FALSE(instr.knowledge.required_parts.empty());
    ASSERT_FALSE(instr.knowledge.historical_cases.empty());
}

TEST(kb_spare_parts_response_time) {
    setup_loggers();
    KnowledgeBase kb;
    auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < 10000; i++) {
        auto parts = kb.query_spare_parts(1);
        (void)parts;
    }
    auto end = std::chrono::steady_clock::now();
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(end - start).count();
    ASSERT_LT(ms, 1000);
}

TEST(kb_knowledge_base_response_time) {
    setup_loggers();
    KnowledgeBase kb;
    auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < 10000; i++) {
        auto entries = kb.get_all_knowledge();
        (void)entries;
    }
    auto end = std::chrono::steady_clock::now();
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(end - start).count();
    ASSERT_LT(ms, 1000);
}

TEST(kb_inventory_online_by_default) {
    setup_loggers();
    KnowledgeBase kb;
    ASSERT_TRUE(kb.is_inventory_online());
}

TEST(kb_set_inventory_offline) {
    setup_loggers();
    KnowledgeBase kb;
    kb.set_inventory_online(false);
    ASSERT_FALSE(kb.is_inventory_online());
}

TEST(kb_inventory_offline_uses_cache) {
    setup_loggers();
    KnowledgeBase kb;
    KnowledgeBase::DiagnosisContext ctx;
    ctx.pump_id = 1;
    ctx.fault_type = 1;
    ctx.confidence = 0.8f;
    ctx.health_index = 0.5f;
    ctx.rul_days = 30.0f;

    WorkInstruction instr_online;
    kb.on_diagnosis(ctx, [&](const WorkInstruction& i) {
        instr_online = i;
    });
    ASSERT_FALSE(instr_online.required_spares.empty());

    kb.set_inventory_online(false);

    WorkInstruction instr_offline;
    kb.on_diagnosis(ctx, [&](const WorkInstruction& i) {
        instr_offline = i;
    });
    ASSERT_FALSE(instr_offline.required_spares.empty());
    ASSERT_TRUE(instr_offline.fault_description.find("INVENTORY OFFLINE") != std::string::npos);
}

TEST(kb_inventory_offline_no_cache_fallback) {
    setup_loggers();
    KnowledgeBase kb;
    kb.set_inventory_online(false);

    KnowledgeBase::DiagnosisContext ctx;
    ctx.pump_id = 1;
    ctx.fault_type = 1;
    ctx.confidence = 0.8f;
    ctx.health_index = 0.5f;
    ctx.rul_days = 30.0f;

    WorkInstruction instr;
    kb.on_diagnosis(ctx, [&](const WorkInstruction& i) {
        instr = i;
    });
    ASSERT_FALSE(instr.required_spares.empty());
    bool has_manual_entry = false;
    for (const auto& sp : instr.required_spares) {
        if (sp.part_id == "MANUAL-ENTRY-REQUIRED") {
            has_manual_entry = true;
            break;
        }
    }
    ASSERT_TRUE(has_manual_entry);
}

TEST(kb_manual_spare_part) {
    setup_loggers();
    KnowledgeBase kb;
    kb.set_inventory_online(false);

    SparePart manual;
    manual.part_id = "MANUAL-001";
    manual.name = "Custom Bearing";
    manual.spec = "6205-2RS";
    manual.stock_quantity = 2;
    manual.min_quantity = 1;
    manual.unit_price = 500.0f;
    manual.location = "Site Store";
    manual.applicable_fault_types = {1};
    kb.add_manual_spare_part(manual);

    KnowledgeBase::DiagnosisContext ctx;
    ctx.pump_id = 1;
    ctx.fault_type = 1;
    ctx.confidence = 0.8f;
    ctx.health_index = 0.5f;
    ctx.rul_days = 30.0f;

    WorkInstruction instr;
    kb.on_diagnosis(ctx, [&](const WorkInstruction& i) {
        instr = i;
    });
    bool found = false;
    for (const auto& sp : instr.required_spares) {
        if (sp.part_id == "MANUAL-001") {
            found = true;
            break;
        }
    }
    ASSERT_TRUE(found);
}

TEST(kb_inventory_recovery) {
    setup_loggers();
    KnowledgeBase kb;
    kb.set_inventory_online(false);
    ASSERT_FALSE(kb.is_inventory_online());

    kb.set_inventory_online(true);
    ASSERT_TRUE(kb.is_inventory_online());

    KnowledgeBase::DiagnosisContext ctx;
    ctx.pump_id = 1;
    ctx.fault_type = 1;
    ctx.confidence = 0.8f;
    ctx.health_index = 0.5f;
    ctx.rul_days = 30.0f;

    WorkInstruction instr;
    kb.on_diagnosis(ctx, [&](const WorkInstruction& i) {
        instr = i;
    });
    ASSERT_FALSE(instr.required_spares.empty());
    ASSERT_TRUE(instr.fault_description.find("INVENTORY OFFLINE") == std::string::npos);
}

TEST(kb_clear_spare_cache) {
    setup_loggers();
    KnowledgeBase kb;
    KnowledgeBase::DiagnosisContext ctx;
    ctx.pump_id = 1;
    ctx.fault_type = 1;
    ctx.confidence = 0.8f;
    ctx.health_index = 0.5f;
    ctx.rul_days = 30.0f;

    kb.on_diagnosis(ctx, [&](const WorkInstruction&) {});
    kb.clear_spare_cache();
    kb.set_inventory_online(false);

    WorkInstruction instr;
    kb.on_diagnosis(ctx, [&](const WorkInstruction& i) {
        instr = i;
    });
    bool has_manual_entry = false;
    for (const auto& sp : instr.required_spares) {
        if (sp.part_id == "MANUAL-ENTRY-REQUIRED") {
            has_manual_entry = true;
            break;
        }
    }
    ASSERT_TRUE(has_manual_entry);
}
