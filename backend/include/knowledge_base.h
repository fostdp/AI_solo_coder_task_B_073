#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include <map>
#include <mutex>
#include <functional>
#include <random>

#include "common.h"
#include "spare_parts_linker.h"

class KnowledgeBase {
public:
    struct DiagnosisContext {
        uint8_t pump_id;
        uint8_t fault_type;
        float confidence;
        float health_index;
        float rul_days;
    };

    using InstructionCallback = std::function<void(const WorkInstruction&)>;

    KnowledgeBase();
    ~KnowledgeBase();

    KnowledgeBase(const KnowledgeBase&) = delete;
    KnowledgeBase& operator=(const KnowledgeBase&) = delete;

    void on_diagnosis(const DiagnosisContext& ctx, InstructionCallback callback);

    std::vector<SparePart> query_spare_parts(uint8_t fault_type) const;
    KnowledgeEntry query_knowledge(uint8_t fault_type) const;
    std::vector<SparePart> get_all_spares() const;
    std::vector<KnowledgeEntry> get_all_knowledge() const;

    void add_manual_spare_part(const SparePart& part);
    void set_inventory_online(bool online);
    bool is_inventory_online() const;
    void clear_spare_cache();

    SparePartsLinker& get_spare_parts_linker() { return spare_parts_linker_; }

private:
    void initialize_knowledge_base();
    std::string generate_instruction_id();
    std::vector<SparePart> query_spare_parts_with_fallback(uint8_t fault_type) const;

    SparePartsLinker spare_parts_linker_;
    std::map<uint8_t, KnowledgeEntry> knowledge_entries_;
    mutable std::mutex kb_mutex_;
    std::mt19937 rng_{42};
};
