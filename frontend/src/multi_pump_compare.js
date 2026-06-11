const PUMP_COLORS = ['#00d4ff', '#10b981', '#f59e0b', '#ef4444'];
const RADAR_DIMS = ['振动', '温度', 'RUL', '故障概率', '退化'];
const RADAR_KEYS = ['vibration_score', 'temperature_score', 'rul_score', 'fault_probability_score', 'degradation_score'];

export class MultiPumpComparePanel {
    constructor() {
        this.healthRanking = [];
        this.pumpData = {};
    }

    updateRanking(ranking) {
        this.healthRanking = ranking;
    }

    updatePumpData(pumpData) {
        this.pumpData = pumpData;
    }

    renderRanking(container) {
        container.innerHTML = '';
        if (this.healthRanking.length === 0) {
            container.innerHTML = '<div style="color:#888;text-align:center;padding:10px">等待排行数据...</div>';
            return;
        }

        const table = document.createElement('table');
        table.className = 'ranking-table';
        table.innerHTML = `
            <thead><tr><th>排名</th><th>泵</th><th>综合评分</th><th>状态</th></tr></thead>
        `;
        const tbody = document.createElement('tbody');
        for (const s of this.healthRanking) {
            const pump = this.pumpData[s.pump_id] || {};
            const scorePct = Math.round(s.overall_score * 100);
            const color = scorePct > 70 ? 'var(--success)' : scorePct > 40 ? 'var(--warn)' : 'var(--danger)';
            const status = pump.status || 'unknown';
            const statusLabel = status === 'normal' ? '正常' : status === 'warning' ? '警告' : status === 'critical' ? '危急' : status === 'degraded' ? '退化' : '未知';
            const tr = document.createElement('tr');
            tr.innerHTML = `
                <td style="color:${PUMP_COLORS[s.pump_id - 1] || '#fff'};font-weight:bold">#${s.rank}</td>
                <td>PUMP-${s.pump_id}</td>
                <td style="color:${color};font-weight:bold">${scorePct}%</td>
                <td><span class="pump-status ${status}">${statusLabel}</span></td>
            `;
            tbody.appendChild(tr);
        }
        table.appendChild(tbody);
        container.appendChild(table);
    }

    drawRadarChart(canvas) {
        if (!canvas) return;
        const ctx = canvas.getContext('2d');
        const W = canvas.width, H = canvas.height;
        const cx = W / 2, cy = H / 2;
        const R = Math.min(W, H) / 2 - 40;

        ctx.clearRect(0, 0, W, H);
        const n = RADAR_DIMS.length;

        for (let ring = 1; ring <= 5; ring++) {
            const r = R * ring / 5;
            ctx.beginPath();
            for (let i = 0; i <= n; i++) {
                const angle = (Math.PI * 2 * (i % n)) / n - Math.PI / 2;
                const x = cx + r * Math.cos(angle);
                const y = cy + r * Math.sin(angle);
                if (i === 0) ctx.moveTo(x, y); else ctx.lineTo(x, y);
            }
            ctx.strokeStyle = 'rgba(255,255,255,0.15)';
            ctx.stroke();
        }

        for (let i = 0; i < n; i++) {
            const angle = (Math.PI * 2 * i) / n - Math.PI / 2;
            ctx.beginPath();
            ctx.moveTo(cx, cy);
            ctx.lineTo(cx + R * Math.cos(angle), cy + R * Math.sin(angle));
            ctx.strokeStyle = 'rgba(255,255,255,0.2)';
            ctx.stroke();

            const lx = cx + (R + 20) * Math.cos(angle);
            const ly = cy + (R + 20) * Math.sin(angle);
            ctx.fillStyle = '#aab';
            ctx.font = '11px sans-serif';
            ctx.textAlign = 'center';
            ctx.textBaseline = 'middle';
            ctx.fillText(RADAR_DIMS[i], lx, ly);
        }

        for (const s of this.healthRanking) {
            if (s.pump_id < 1 || s.pump_id > 4) continue;
            ctx.beginPath();
            for (let i = 0; i <= n; i++) {
                const key = RADAR_KEYS[i % n];
                const val = s[key] || 0;
                const angle = (Math.PI * 2 * (i % n)) / n - Math.PI / 2;
                const r = R * Math.max(0, Math.min(1, val));
                const x = cx + r * Math.cos(angle);
                const y = cy + r * Math.sin(angle);
                if (i === 0) ctx.moveTo(x, y); else ctx.lineTo(x, y);
            }
            ctx.strokeStyle = PUMP_COLORS[s.pump_id - 1];
            ctx.lineWidth = 2;
            ctx.stroke();
            ctx.fillStyle = PUMP_COLORS[s.pump_id - 1] + '33';
            ctx.fill();
            ctx.lineWidth = 1;
        }
    }
}
