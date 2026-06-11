const API_BASE = window.location.protocol + '//' + window.location.hostname + ':8080';

export class SparePartsLinkerPanel {
    constructor() {
        this.spareParts = [];
        this.knowledgeEntries = [];
        this.workInstructions = [];
    }

    updateInstructions(instr) {
        this.workInstructions.unshift(instr);
        if (this.workInstructions.length > 20) this.workInstructions.pop();
    }

    setSpareParts(parts) {
        this.spareParts = parts;
    }

    setKnowledgeEntries(entries) {
        this.knowledgeEntries = entries;
    }

    renderSpares(container) {
        container.innerHTML = '';
        if (this.spareParts.length === 0) {
            container.innerHTML = '<div style="color:#888;text-align:center;padding:10px">等待备件数据...</div>';
            return;
        }

        const table = document.createElement('table');
        table.className = 'spare-table';
        table.innerHTML = `<thead><tr><th>编号</th><th>名称</th><th>规格</th><th>库存</th><th>最低</th><th>单价</th><th>位置</th></tr></thead>`;
        const tbody = document.createElement('tbody');
        for (const sp of this.spareParts) {
            const stockColor = sp.stock_quantity <= sp.min_quantity ? 'var(--danger)' : 'var(--success)';
            const tr = document.createElement('tr');
            tr.innerHTML = `
                <td>${sp.part_id}</td>
                <td>${sp.name}</td>
                <td>${sp.spec}</td>
                <td style="color:${stockColor};font-weight:bold">${sp.stock_quantity}</td>
                <td>${sp.min_quantity}</td>
                <td>¥${sp.unit_price ? sp.unit_price.toFixed(0) : '-'}</td>
                <td>${sp.location}</td>
            `;
            tbody.appendChild(tr);
        }
        table.appendChild(tbody);
        container.appendChild(table);
    }

    renderKnowledge(container) {
        container.innerHTML = '';
        if (this.knowledgeEntries.length === 0) {
            container.innerHTML = '<div style="color:#888;text-align:center;padding:10px">等待知识库数据...</div>';
            return;
        }

        for (const ke of this.knowledgeEntries) {
            const card = document.createElement('div');
            card.className = 'kb-entry';
            card.innerHTML = `
                <div style="font-weight:bold;color:var(--primary);margin-bottom:4px">${ke.title}</div>
                <div style="font-size:11px;color:#888;margin-bottom:6px">故障类型: ${ke.fault_type} | 预计工时: ${ke.estimated_hours}h</div>
                <div style="white-space:pre-wrap;font-size:12px;max-height:120px;overflow-y:auto;color:#ccc">${ke.procedure}</div>
                <div style="margin-top:6px;font-size:11px;color:#fbbf24;white-space:pre-wrap">⚠ ${ke.precautions}</div>
            `;
            container.appendChild(card);
        }
    }

    renderInstructions(container) {
        container.innerHTML = '';
        if (this.workInstructions.length === 0) {
            container.innerHTML = '<div style="color:#888;text-align:center;padding:10px">暂无维修指导书</div>';
            return;
        }

        for (const instr of this.workInstructions) {
            const card = document.createElement('div');
            card.className = 'instruction-card';
            const priorityLabel = instr.priority <= 1 ? '🔴 紧急' : instr.priority <= 2 ? '🟠 高' : instr.priority <= 3 ? '🟡 中' : '🟢 低';
            card.innerHTML = `
                <div style="font-weight:bold;color:var(--primary)">${instr.fault_description || '维修指导书'}</div>
                <div style="font-size:11px;color:#888">优先级: ${priorityLabel} | 泵: PUMP-${instr.pump_id} | 时间: ${instr.generated_at || '-'}</div>
                ${instr.required_spares && instr.required_spares.length > 0 ? `<div style="margin-top:4px;font-size:11px">备件: ${instr.required_spares.map(s => s.name).join(', ')}</div>` : ''}
                ${instr.knowledge ? `<div style="margin-top:4px;font-size:11px;color:#aab">维修流程: ${instr.knowledge.title || '-'} (${instr.knowledge.estimated_hours || '?'}h)</div>` : ''}
            `;
            container.appendChild(card);
        }
    }

    async fetchSpareParts(faultType) {
        try {
            const url = faultType !== undefined
                ? `${API_BASE}/api/spare-parts?fault_type=${faultType}`
                : `${API_BASE}/api/spare-parts`;
            const resp = await fetch(url);
            const data = await resp.json();
            this.spareParts = data;
            return data;
        } catch (e) {
            console.error('Failed to fetch spare parts:', e);
            return [];
        }
    }

    async fetchKnowledge() {
        try {
            const resp = await fetch(`${API_BASE}/api/knowledge-base`);
            const data = await resp.json();
            this.knowledgeEntries = data;
            return data;
        } catch (e) {
            console.error('Failed to fetch knowledge:', e);
            return [];
        }
    }
}
