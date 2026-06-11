export class AdaptiveThresholdPanel {
    constructor() {
        this.thresholds = [];
    }

    updateThresholds(thresholds) {
        this.thresholds = thresholds;
    }

    render(container) {
        container.innerHTML = '';
        if (this.thresholds.length === 0) {
            container.innerHTML = '<div style="color:#888;text-align:center;padding:10px">等待阈值数据...</div>';
            return;
        }

        const table = document.createElement('table');
        table.className = 'threshold-table';
        table.innerHTML = `
            <thead><tr><th>泵</th><th>类型</th><th>位置</th><th>告警阈值</th><th>危险阈值</th><th>异常分</th></tr></thead>
        `;
        const tbody = document.createElement('tbody');
        for (const t of this.thresholds) {
            const tr = document.createElement('tr');
            tr.innerHTML = `
                <td>PUMP-${t.pump_id}</td>
                <td>${t.sensor_type}</td>
                <td>${t.location}</td>
                <td style="color:var(--warn)">${t.warning_threshold ? t.warning_threshold.toFixed(3) : '-'}</td>
                <td style="color:var(--danger)">${t.danger_threshold ? t.danger_threshold.toFixed(3) : '-'}</td>
                <td style="color:${t.anomaly_score > 0.7 ? 'var(--danger)' : t.anomaly_score > 0.4 ? 'var(--warn)' : 'var(--success)'}">${t.anomaly_score ? t.anomaly_score.toFixed(3) : '-'}</td>
            `;
            tbody.appendChild(tr);
        }
        table.appendChild(tbody);
        container.appendChild(table);
    }
}
