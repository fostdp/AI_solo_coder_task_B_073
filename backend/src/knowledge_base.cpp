#include <algorithm>
#include <chrono>
#include <spdlog/spdlog.h>

#include "knowledge_base.h"

KnowledgeBase::KnowledgeBase() {
    spare_parts_linker_.initialize({
        {"SP-BRG-DE-001", "DE Bearing Assembly", "6319-2RS C3", 4, 2, 2850.0f, "Warehouse-A-03", {1, 2, 3}},
        {"SP-BRG-NDE-001", "NDE Bearing Assembly", "6319-2RS C3", 4, 2, 2850.0f, "Warehouse-A-03", {1, 2, 3}},
        {"SP-BRG-INNER-001", "Inner Race Replacement", "6319-IR", 8, 4, 680.0f, "Warehouse-A-04", {1}},
        {"SP-BRG-OUTER-001", "Outer Race Replacement", "6319-OR", 8, 4, 720.0f, "Warehouse-A-04", {2}},
        {"SP-BRG-ROLLER-001", "Rolling Element Set", "6319-RE-9PCS", 12, 6, 450.0f, "Warehouse-A-04", {3}},
        {"SP-SEAL-MECH-001", "Mechanical Seal Assembly", "MSEAL-200-DN80", 6, 3, 4200.0f, "Warehouse-B-01", {4}},
        {"SP-SEAL-O-RING-001", "O-ring Seal Kit", "OR-DN80-VITON", 20, 10, 120.0f, "Warehouse-B-01", {4}},
        {"SP-SEAL-GASKET-001", "Seal Gasket Set", "GSK-DN80-SET", 15, 8, 85.0f, "Warehouse-B-02", {4}},
        {"SP-SHAFT-COUPLING", "Shaft Coupling", "FLC-80", 3, 1, 5600.0f, "Warehouse-C-01", {1, 2, 3}},
        {"SP-LUBRICANT-001", "Bearing Grease", "SKF LGMT2-1KG", 30, 15, 45.0f, "Warehouse-D-01", {1, 2, 3}},
        {"SP-LOCKNUT-001", "Bearing Lock Nut", "KM-19", 10, 5, 35.0f, "Warehouse-D-02", {1, 2, 3}},
        {"SP-LOCKWASHER-001", "Bearing Lock Washer", "MB-19", 10, 5, 18.0f, "Warehouse-D-02", {1, 2, 3}},
    });
    initialize_knowledge_base();
}

KnowledgeBase::~KnowledgeBase() = default;

void KnowledgeBase::on_diagnosis(const DiagnosisContext& ctx, InstructionCallback callback) {
    std::lock_guard<std::mutex> lock(kb_mutex_);

    auto spare_parts = query_spare_parts_with_fallback(ctx.fault_type);
    auto knowledge = query_knowledge(ctx.fault_type);

    WorkInstruction instr;
    instr.instruction_id = generate_instruction_id();
    instr.pump_id = ctx.pump_id;
    instr.fault_type = ctx.fault_type;
    instr.confidence = ctx.confidence;
    instr.required_spares = spare_parts;
    instr.knowledge = knowledge;
    instr.generated_at = std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count());

    if (ctx.rul_days < 7) instr.priority = 1;
    else if (ctx.rul_days < 15) instr.priority = 2;
    else if (ctx.rul_days < 30) instr.priority = 3;
    else instr.priority = 4;

    switch (ctx.fault_type) {
        case 1: instr.fault_description = "Inner race bearing fault detected"; break;
        case 2: instr.fault_description = "Outer race bearing fault detected"; break;
        case 3: instr.fault_description = "Rolling element bearing fault detected"; break;
        case 4: instr.fault_description = "Seal failure detected"; break;
        default: instr.fault_description = "Unknown fault type"; break;
    }

    instr.fault_description += " (confidence: " + std::to_string(static_cast<int>(ctx.confidence * 100))
                             + "%, health: " + std::to_string(static_cast<int>(ctx.health_index * 100))
                             + "%, RUL: " + std::to_string(static_cast<int>(ctx.rul_days)) + " days)";

    if (!spare_parts_linker_.is_inventory_online()) {
        instr.fault_description += " [INVENTORY OFFLINE - using cached data]";
    }

    spdlog::get("knowledge")->info(
        "Work instruction generated: {} for pump {} fault {} priority {} inventory={}",
        instr.instruction_id, ctx.pump_id, fault_type_name(ctx.fault_type), instr.priority,
        spare_parts_linker_.is_inventory_online() ? "online" : "offline");

    if (callback) callback(instr);
}

std::vector<SparePart> KnowledgeBase::query_spare_parts(uint8_t fault_type) const {
    return spare_parts_linker_.query_spare_parts(fault_type);
}

KnowledgeEntry KnowledgeBase::query_knowledge(uint8_t fault_type) const {
    auto it = knowledge_entries_.find(fault_type);
    if (it != knowledge_entries_.end()) return it->second;

    KnowledgeEntry empty;
    empty.fault_type = fault_type;
    empty.title = "Unknown fault type";
    empty.procedure = "Consult manufacturer documentation";
    empty.precautions = "Follow standard safety protocols";
    empty.estimated_hours = 8;
    return empty;
}

std::vector<SparePart> KnowledgeBase::get_all_spares() const {
    return spare_parts_linker_.get_all_spares();
}

std::vector<KnowledgeEntry> KnowledgeBase::get_all_knowledge() const {
    std::lock_guard<std::mutex> lock(kb_mutex_);
    std::vector<KnowledgeEntry> result;
    for (const auto& [ft, entry] : knowledge_entries_) {
        result.push_back(entry);
    }
    return result;
}

std::string KnowledgeBase::generate_instruction_id() {
    std::uniform_int_distribution<uint32_t> dist(0, 0xFFFFFFFF);
    uint32_t v1 = dist(rng_), v2 = dist(rng_);
    char buf[37];
    std::snprintf(buf, sizeof(buf), "%08x-%04x-4%03x-%04x-%08x0000",
        v1, v2 & 0xFFFF, dist(rng_) & 0x0FFF, (dist(rng_) & 0x3FFF) | 0x8000, dist(rng_));
    return std::string(buf, 36);
}

std::vector<SparePart> KnowledgeBase::query_spare_parts_with_fallback(uint8_t fault_type) const {
    return spare_parts_linker_.query_spare_parts_with_fallback(fault_type);
}

void KnowledgeBase::add_manual_spare_part(const SparePart& part) {
    spare_parts_linker_.add_manual_spare_part(part);
}

void KnowledgeBase::set_inventory_online(bool online) {
    spare_parts_linker_.set_inventory_online(online);
}

bool KnowledgeBase::is_inventory_online() const {
    return spare_parts_linker_.is_inventory_online();
}

void KnowledgeBase::clear_spare_cache() {
    spare_parts_linker_.clear_cache();
}

void KnowledgeBase::initialize_knowledge_base() {
    knowledge_entries_[1] = {
        "KB-IR-001", 1,
        "Inner Race Bearing Fault Repair Procedure",
        "1. Shutdown pump and lockout/tagout\n"
        "2. Remove motor and coupling assembly\n"
        "3. Extract DE bearing housing\n"
        "4. Remove damaged inner race using hydraulic puller\n"
        "5. Clean shaft journal and measure dimensions\n"
        "6. Heat new inner race to 80-100C using induction heater\n"
        "7. Press new inner race onto shaft journal\n"
        "8. Reassemble bearing housing with new rollers and cage\n"
        "9. Install new seal and lock nut\n"
        "10. Reassemble motor and coupling\n"
        "11. Align coupling (max 0.05mm offset)\n"
        "12. Test run at low speed, monitor vibration",
        "CAUTION: Never use open flame to heat bearings\n"
        "CAUTION: Maximum bearing heating temperature 120C\n"
        "CAUTION: Verify shaft runout < 0.02mm before assembly\n"
        "WARNING: Ensure lockout/tagout before disassembly\n"
        "NOTE: Replace both DE and NDE bearings if either is damaged",
        16,
        {"SP-BRG-INNER-001", "SP-BRG-ROLLER-001", "SP-LUBRICANT-001", "SP-LOCKNUT-001", "SP-LOCKWASHER-001"},
        {"CASE-2024-003: PUMP-2 inner race fault, replaced in 14h, RUL extended 280 days",
         "CASE-2024-017: PUMP-1 inner race spalling detected early via envelope analysis"}
    };

    knowledge_entries_[2] = {
        "KB-OR-001", 2,
        "Outer Race Bearing Fault Repair Procedure",
        "1. Shutdown pump and lockout/tagout\n"
        "2. Remove motor and coupling assembly\n"
        "3. Extract DE bearing housing\n"
        "4. Remove bearing cap and extract outer race\n"
        "5. Inspect housing bore for wear (max 0.03mm ovality)\n"
        "6. Clean housing and apply thin film of bearing grease\n"
        "7. Press new outer race into housing\n"
        "8. Install new rollers and cage assembly\n"
        "9. Reassemble with new seals\n"
        "10. Reassemble motor and coupling\n"
        "11. Align coupling and verify alignment\n"
        "12. Test run with vibration monitoring",
        "CAUTION: Check housing bore for fretting damage\n"
        "CAUTION: Outer race must seat fully against shoulder\n"
        "WARNING: Housing repair sleeve may be needed if bore is worn\n"
        "NOTE: BPFO frequency should disappear after repair",
        14,
        {"SP-BRG-OUTER-001", "SP-BRG-ROLLER-001", "SP-LUBRICANT-001", "SP-LOCKNUT-001"},
        {"CASE-2024-008: PUMP-3 outer race fault, housing bore repaired, 12h downtime",
         "CASE-2023-045: PUMP-4 outer race crack detected via vibration trending"}
    };

    knowledge_entries_[3] = {
        "KB-RE-001", 3,
        "Rolling Element Bearing Fault Repair Procedure",
        "1. Shutdown pump and lockout/tagout\n"
        "2. Remove motor and coupling assembly\n"
        "3. Extract bearing housing assembly\n"
        "4. Disassemble bearing: remove cage, rollers, and races\n"
        "5. Inspect all components for secondary damage\n"
        "6. Replace roller set (always replace as complete set)\n"
        "7. Inspect inner and outer race surfaces\n"
        "8. If races are damaged, replace entire bearing assembly\n"
        "9. Reassemble with new cage and roller set\n"
        "10. Pack with correct grade and quantity of grease\n"
        "11. Reassemble and align\n"
        "12. Run-in procedure: 25% speed 30min, 50% 30min, 100%",
        "CAUTION: Always replace rollers as a complete set\n"
        "CAUTION: Never mix rollers from different batches\n"
        "WARNING: Check for contamination in lubricant\n"
        "NOTE: BSF frequency confirms rolling element fault",
        12,
        {"SP-BRG-ROLLER-001", "SP-BRG-DE-001", "SP-LUBRICANT-001", "SP-LOCKNUT-001", "SP-LOCKWASHER-001"},
        {"CASE-2024-012: PUMP-1 roller spalling, full bearing replacement required",
         "CASE-2023-031: PUMP-2 rolling element wear detected via kurtosis increase"}
    };

    knowledge_entries_[4] = {
        "KB-SEAL-001", 4,
        "Seal Failure Repair Procedure",
        "1. Shutdown pump and isolate from system\n"
        "2. Drain pump casing and seal chamber\n"
        "3. Remove seal cover plate\n"
        "4. Extract mechanical seal assembly\n"
        "5. Inspect seal faces for wear, cracking, or contamination\n"
        "6. Clean seal chamber and verify dimensions\n"
        "7. Install new mechanical seal with O-rings\n"
        "8. Verify seal gap per manufacturer specification\n"
        "9. Reassemble seal cover with new gaskets\n"
        "10. Refill and vent seal chamber\n"
        "11. Start pump and check for leaks\n"
        "12. Monitor seal temperature for 24 hours",
        "CAUTION: Seal faces are precision lapped - do not touch with bare hands\n"
        "CAUTION: Verify coolant flow to seal chamber before startup\n"
        "WARNING: Seal leak detection must be active during operation\n"
        "NOTE: Sub-synchronous vibration at 0.5x indicates seal whirl",
        10,
        {"SP-SEAL-MECH-001", "SP-SEAL-O-RING-001", "SP-SEAL-GASKET-001", "SP-LUBRICANT-001"},
        {"CASE-2024-005: PUMP-3 seal leak, replaced in 8h, zero leak confirmed",
         "CASE-2023-022: PUMP-1 seal face cracking detected via temperature rise"}
    };

    knowledge_entries_[0] = {
        "KB-NORMAL-001", 0,
        "Normal Operation Monitoring Protocol",
        "1. Verify all sensor readings within normal ranges\n"
        "2. Check vibration RMS < 2.0 mm/s\n"
        "3. Check bearing temperatures < 55C\n"
        "4. Verify no trend degradation over 24h\n"
        "5. Record baseline spectral signature",
        "NOTE: Regular monitoring ensures early detection\n"
        "NOTE: Update baseline every 30 days",
        0,
        {},
        {}
    };
}
