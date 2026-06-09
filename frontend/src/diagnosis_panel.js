const API_BASE = window.location.protocol + '//' + window.location.hostname + ':8080';
const WS_URL = 'ws://' + window.location.hostname + ':8080/ws';

const FAULT_LABELS = { normal: '正常', inner_race: '内圈故障', outer_race: '外圈故障', rolling_element: '滚动体故障', seal_failure: '密封失效' };
const SEVERITY_LABELS = { none: '无', minor: '轻微', moderate: '中等', severe: '严重', critical: '危急' };

export class DiagnosisPanel {
    constructor(pump3dViewer) {
        this.viewer = pump3dViewer;
        this.ws = null;
        this.pumpData = {};
        this.alertList = [];
        this.selectedPump = 1;
        this.sensorDetailOpen = false;

        for (let i = 1; i <= 4; i++) {
            this.pumpData[i] = {
                pump_id: i, name: `PUMP-${i}`, status: 'unknown',
                health_index: 0, fault_type: 'normal', severity: 'none',
                rul_days: 0, last_update_ms: 0,
                diagnosis: null, prediction: null, latestReadings: {}
            };
        }

        this.viewer.onSensorClick = (data) => this.openSensorDetail(data);
        this.viewer.pumpData = this.pumpData;

        this._initWebSocket();
        this._initUI();
        this._fetchInitialData();
        this._startClock();
    }

    _initWebSocket() {
        const connect = () => {
            this.ws = new WebSocket(WS_URL);
            this.ws.onopen = () => {
                document.getElementById('ws-status').classList.add('online');
                document.getElementById('ws-status').classList.remove('offline');
                this.ws.send(JSON.stringify({ action: 'subscribe', topics: ['sensor_data', 'diagnosis', 'prediction', 'alert'] }));
            };
            this.ws.onclose = () => {
                document.getElementById('ws-status').classList.remove('online');
                document.getElementById('ws-status').classList.add('offline');
                setTimeout(connect, 3000);
            };
            this.ws.onerror = () => { this.ws.close(); };
            this.ws.onmessage = (event) => {
                try { this._handleWSMessage(JSON.parse(event.data)); } catch (e) {}
            };
        };
        connect();
    }

    _handleWSMessage(msg) {
        const { topic, data } = msg;
        if (!data) return;

        if (topic === 'sensor_data') {
            const pid = data.pump_id;
            if (data.readings) {
                data.readings.forEach(r => { if (this.pumpData[pid]) this.pumpData[pid].latestReadings[r.sensor_id] = r; });
            }
        } else if (topic === 'diagnosis') {
            const pid = data.pump_id;
            if (this.pumpData[pid]) {
                this.pumpData[pid].diagnosis = data;
                this.pumpData[pid].fault_type = data.fault_type;
                this.pumpData[pid].severity = data.severity;
                if (data.severity === 'critical') this.pumpData[pid].status = 'critical';
                else if (data.severity === 'severe' || data.severity === 'moderate') this.pumpData[pid].status = 'warning';
                else if (data.fault_type !== 'normal') this.pumpData[pid].status = 'degraded';
                else this.pumpData[pid].status = 'normal';
            }
            this._updateLeftPanel();
            this._updateDiagnosisPanel();
        } else if (topic === 'prediction') {
            const pid = data.pump_id;
            if (this.pumpData[pid]) {
                this.pumpData[pid].prediction = data;
                this.pumpData[pid].health_index = data.health_index;
                this.pumpData[pid].rul_days = data.rul_days;
            }
            this._updateLeftPanel();
            this._updatePredictionPanel();
        } else if (topic === 'alert') {
            this.alertList.unshift(data);
            if (this.alertList.length > 50) this.alertList.pop();
            this._showToast(data);
            this._updateAlertPanel();
        }
    }

    _initUI() {
        const selector = document.getElementById('pump-selector');
        for (let i = 1; i <= 4; i++) {
            const btn = document.createElement('button');
            btn.className = 'pump-btn' + (i === 1 ? ' active' : '');
            btn.textContent = `PUMP-${i}`;
            btn.onclick = () => this._selectPump(i);
            selector.appendChild(btn);
        }
        this._updateLeftPanel();
        this._updateDiagnosisPanel();
        this._updatePredictionPanel();
        this._updateAlertPanel();
        this._updateMaintenancePanel();
    }

    _selectPump(id) {
        this.selectedPump = id;
        this.viewer.selectPump(id);
        document.querySelectorAll('.pump-btn').forEach((btn, i) => btn.classList.toggle('active', i + 1 === id));
        document.querySelectorAll('.pump-card').forEach((card, i) => card.classList.toggle('active', i + 1 === id));
        this._updateDiagnosisPanel();
        this._updatePredictionPanel();
        if (this.sensorDetailOpen) this._closeSensorDetail();
    }

    _updateLeftPanel() {
        const panel = document.getElementById('left-panel');
        panel.innerHTML = '';
        for (let i = 1; i <= 4; i++) {
            const p = this.pumpData[i];
            const healthPct = Math.round(p.health_index * 100);
            const rulPct = Math.min(Math.round(p.rul_days / 365 * 100), 100);
            const healthColor = healthPct > 70 ? 'var(--success)' : healthPct > 40 ? 'var(--warn)' : 'var(--danger)';
            const rulColor = rulPct > 50 ? 'var(--success)' : rulPct > 20 ? 'var(--warn)' : 'var(--danger)';

            const card = document.createElement('div');
            card.className = 'pump-card' + (i === this.selectedPump ? ' active' : '');
            card.onclick = () => this._selectPump(i);
            card.innerHTML = `
                <div class="pump-card-header">
                    <span class="pump-name">${p.name}</span>
                    <span class="pump-status ${p.status}">${p.status === 'normal' ? '正常' : p.status === 'warning' ? '警告' : p.status === 'critical' ? '危急' : p.status === 'degraded' ? '退化' : '未知'}</span>
                </div>
                <div class="pump-metrics">
                    <div class="metric"><span class="metric-label">健康指数:</span><span class="metric-value" style="color:${healthColor}">${healthPct}%</span></div>
                    <div class="metric"><span class="metric-label">RUL:</span><span class="metric-value" style="color:${rulColor}">${p.rul_days ? p.rul_days.toFixed(1) : '-'}天</span></div>
                    <div class="metric"><span class="metric-label">故障:</span><span class="metric-value">${FAULT_LABELS[p.fault_type] || '-'}</span></div>
                    <div class="metric"><span class="metric-label">严重度:</span><span class="metric-value">${SEVERITY_LABELS[p.severity] || '-'}</span></div>
                </div>
                <div class="health-bar"><div class="health-fill" style="width:${healthPct}%;background:${healthColor}"></div></div>
                <div class="rul-bar"><div class="rul-fill" style="width:${rulPct}%;background:${rulColor}"></div></div>
            `;
            panel.appendChild(card);
        }
    }

    _updateDiagnosisPanel() {
        const panel = document.getElementById('diagnosis-panel');
        const diag = this.pumpData[this.selectedPump]?.diagnosis;
        if (!diag) {
            panel.innerHTML = '<div class="diagnosis-card"><div class="diag-header"><span style="font-size:12px">等待诊断数据...</span></div></div>';
            return;
        }
        const confPct = Math.round(diag.confidence * 100);
        panel.innerHTML = `
            <div class="diagnosis-card">
                <div class="diag-header">
                    <span style="font-size:12px">PUMP-${this.selectedPump}</span>
                    <span class="fault-badge ${diag.fault_type}">${FAULT_LABELS[diag.fault_type] || diag.fault_type}</span>
                </div>
                <div style="font-size:11px;color:var(--text-dim);margin-bottom:4px">严重度: <span style="color:${diag.severity === 'critical' || diag.severity === 'severe' ? 'var(--danger)' : diag.severity === 'moderate' ? 'var(--warn)' : 'var(--success)'}">${SEVERITY_LABELS[diag.severity] || diag.severity}</span></div>
                <div style="font-size:11px;color:var(--text-dim)">置信度: ${confPct}%<div class="confidence-bar"><div class="confidence-fill" style="width:${confPct}%"></div></div></div>
                ${diag.affected_sensors?.length > 0 ? `<div style="font-size:10px;color:var(--text-dim);margin-top:4px">影响传感器: ${diag.affected_sensors.slice(0, 8).join(', ')}${diag.affected_sensors.length > 8 ? '...' : ''}</div>` : ''}
                ${diag.details ? `<div style="font-size:10px;color:var(--text-dim);margin-top:4px">${diag.details.substring(0, 120)}</div>` : ''}
            </div>`;
    }

    _updatePredictionPanel() {
        const panel = document.getElementById('prediction-panel');
        const pred = this.pumpData[this.selectedPump]?.prediction;
        if (!pred) {
            panel.innerHTML = '<div class="diagnosis-card"><span style="font-size:12px">等待预测数据...</span></div>';
            return;
        }
        const rulColor = pred.rul_days > 90 ? 'var(--success)' : pred.rul_days > 30 ? 'var(--warn)' : 'var(--danger)';
        const hiPct = Math.round(pred.health_index * 100);
        const hiColor = hiPct > 70 ? 'var(--success)' : hiPct > 40 ? 'var(--warn)' : 'var(--danger)';
        panel.innerHTML = `
            <div class="diagnosis-card">
                <div style="font-size:12px;margin-bottom:6px">PUMP-${this.selectedPump} 退化预测</div>
                <div class="pump-metrics">
                    <div class="metric"><span class="metric-label">RUL:</span><span class="metric-value" style="color:${rulColor}">${pred.rul_days.toFixed(1)}天</span></div>
                    <div class="metric"><span class="metric-label">健康指数:</span><span class="metric-value" style="color:${hiColor}">${hiPct}%</span></div>
                    <div class="metric"><span class="metric-label">温度变化率:</span><span class="metric-value">${pred.temp_change_rate?.toFixed(3) || '-'}</span></div>
                    <div class="metric"><span class="metric-label">振动趋势:</span><span class="metric-value">${pred.vibration_trend?.toFixed(3) || '-'}</span></div>
                </div>
                ${pred.rul_days < 30 ? '<div style="color:var(--danger);font-size:11px;margin-top:6px;font-weight:600">⚠ RUL低于30天，已自动生成维修工单</div>' : ''}
            </div>`;
    }

    _updateAlertPanel() {
        const panel = document.getElementById('alert-panel');
        if (this.alertList.length === 0) {
            panel.innerHTML = '<div style="font-size:12px;color:var(--text-dim)">暂无告警</div>';
            return;
        }
        panel.innerHTML = this.alertList.slice(0, 20).map(a => `
            <div class="alert-item ${a.alert_level === 2 ? 'level2' : ''}">
                <div class="alert-time">${a.alert_level === 2 ? '二级告警' : '一级告警'} - PUMP-${a.pump_id}</div>
                <div class="alert-msg">${a.message || ''}</div>
                ${a.alert_id ? `<button class="alert-ack-btn" onclick="window._ackAlert('${a.alert_id}')">确认</button>` : ''}
            </div>`).join('');

        window._ackAlert = async (id) => {
            try {
                await fetch(`${API_BASE}/api/alerts/${id}/acknowledge`, { method: 'POST' });
                this.alertList = this.alertList.filter(a => a.alert_id !== id);
                this._updateAlertPanel();
            } catch (e) {}
        };
    }

    async _updateMaintenancePanel() {
        const panel = document.getElementById('maintenance-panel');
        try {
            const resp = await fetch(`${API_BASE}/api/maintenance`);
            const orders = await resp.json();
            if (orders.length === 0) {
                panel.innerHTML = '<div style="font-size:12px;color:var(--text-dim)">暂无维修工单</div>';
                return;
            }
            panel.innerHTML = orders.slice(0, 10).map(o => `
                <div class="maintenance-item">
                    <div style="font-size:11px;color:#818cf8">工单 ${o.order_id ? o.order_id.substring(0, 8) : '-'}</div>
                    <div style="font-size:11px">PUMP-${o.pump_id} | RUL: ${o.rul_days?.toFixed(1) || '-'}天</div>
                    <div style="font-size:10px;color:var(--text-dim)">${o.description || ''}</div>
                </div>`).join('');
        } catch (e) {
            panel.innerHTML = '<div style="font-size:12px;color:var(--text-dim)">暂无维修工单</div>';
        }
    }

    openSensorDetail(sensorData) {
        this.sensorDetailOpen = true;
        const panel = document.getElementById('sensor-detail');
        panel.classList.add('open');
        document.getElementById('sensor-info').innerHTML = `
            <h3>传感器 #${sensorData.sensorId}</h3>
            <div class="sensor-info-grid">
                <div><span class="metric-label">类型:</span>${sensorData.sensorType}</div>
                <div><span class="metric-label">位置:</span>${sensorData.location}</div>
                <div><span class="metric-label">泵号:</span>PUMP-${this.selectedPump}</div>
                <div><span class="metric-label">状态:</span><span style="color:var(--success)">在线</span></div>
            </div>`;
        this._fetchSensorTrend(sensorData.sensorId);
        this._fetchSensorSpectrum(sensorData.sensorId);
    }

    _closeSensorDetail() {
        this.sensorDetailOpen = false;
        document.getElementById('sensor-detail').classList.remove('open');
    }

    async _fetchSensorTrend(sensorId) {
        const now = Date.now();
        try {
            const resp = await fetch(`${API_BASE}/api/pump/${this.selectedPump}/data?sensor_id=${sensorId}&from=${now - 3600000}&to=${now}`);
            this._drawTrendChart(await resp.json());
        } catch (e) { this._drawTrendChart([]); }
    }

    async _fetchSensorSpectrum(sensorId) {
        try {
            const resp = await fetch(`${API_BASE}/api/pump/${this.selectedPump}/spectrum?sensor_id=${sensorId}`);
            const data = await resp.json();
            this._drawSpectrumChart(data);
            this._drawEnvelopeChart(data);
        } catch (e) { this._drawSpectrumChart({}); this._drawEnvelopeChart({}); }
    }

    _drawTrendChart(data) {
        const canvas = document.getElementById('trend-chart');
        const ctx = canvas.getContext('2d');
        canvas.width = canvas.clientWidth * 2; canvas.height = canvas.clientHeight * 2;
        ctx.scale(2, 2);
        const w = canvas.clientWidth, h = canvas.clientHeight;
        ctx.clearRect(0, 0, w, h);

        ctx.strokeStyle = '#1e3a5f'; ctx.lineWidth = 0.5;
        for (let i = 0; i < 5; i++) { const y = 10 + (h - 20) * i / 4; ctx.beginPath(); ctx.moveTo(40, y); ctx.lineTo(w - 10, y); ctx.stroke(); }

        if (data.length < 2) { ctx.fillStyle = '#64748b'; ctx.font = '11px sans-serif'; ctx.textAlign = 'center'; ctx.fillText('暂无数据', w / 2, h / 2); return; }

        const values = data.map(d => d.value);
        const minV = Math.min(...values), maxV = Math.max(...values), range = maxV - minV || 1;
        const padL = 40, padR = 10, padT = 10, padB = 20;
        const plotW = w - padL - padR, plotH = h - padT - padB;

        ctx.strokeStyle = '#00d4ff'; ctx.lineWidth = 1.5; ctx.beginPath();
        data.forEach((d, i) => {
            const x = padL + (i / (data.length - 1)) * plotW;
            const y = padT + plotH - ((d.value - minV) / range) * plotH;
            if (i === 0) ctx.moveTo(x, y); else ctx.lineTo(x, y);
        });
        ctx.stroke();

        const grad = ctx.createLinearGradient(0, padT, 0, padT + plotH);
        grad.addColorStop(0, 'rgba(0,212,255,0.15)'); grad.addColorStop(1, 'rgba(0,212,255,0)');
        ctx.fillStyle = grad;
        ctx.lineTo(padL + plotW, padT + plotH); ctx.lineTo(padL, padT + plotH); ctx.fill();

        ctx.fillStyle = '#64748b'; ctx.font = '9px sans-serif'; ctx.textAlign = 'right';
        for (let i = 0; i < 5; i++) { ctx.fillText((minV + range * (4 - i) / 4).toFixed(2), padL - 4, padT + plotH * i / 4 + 3); }
    }

    _drawSpectrumChart(data) {
        const canvas = document.getElementById('spectrum-chart');
        const ctx = canvas.getContext('2d');
        canvas.width = canvas.clientWidth * 2; canvas.height = canvas.clientHeight * 2;
        ctx.scale(2, 2);
        const w = canvas.clientWidth, h = canvas.clientHeight;
        ctx.clearRect(0, 0, w, h);

        const fftData = data.fft_data || [];
        if (fftData.length < 2) { ctx.fillStyle = '#64748b'; ctx.font = '11px sans-serif'; ctx.textAlign = 'center'; ctx.fillText('暂无频谱数据', w / 2, h / 2); return; }

        const padL = 40, padR = 10, padT = 10, padB = 20;
        const plotW = w - padL - padR, plotH = h - padT - padB;
        const maxVal = Math.max(...fftData) || 1;

        ctx.strokeStyle = '#1e3a5f'; ctx.lineWidth = 0.5;
        for (let i = 0; i < 5; i++) { const y = padT + plotH * i / 4; ctx.beginPath(); ctx.moveTo(padL, y); ctx.lineTo(w - padR, y); ctx.stroke(); }

        const barW = Math.max(plotW / fftData.length, 1);
        for (let i = 0; i < fftData.length; i++) {
            const x = padL + (i / fftData.length) * plotW;
            const barH = (fftData[i] / maxVal) * plotH;
            const ratio = fftData[i] / maxVal;
            ctx.fillStyle = `rgb(${Math.floor(ratio * 255)},${Math.floor((1 - ratio) * 0.8 * 180)},${Math.floor(0.2 * 255)})`;
            ctx.fillRect(x, padT + plotH - barH, barW, barH);
        }

        ctx.fillStyle = '#64748b'; ctx.font = '9px sans-serif'; ctx.textAlign = 'center';
        ctx.fillText('频率 (Hz)', w / 2, h - 2);
    }

    _drawEnvelopeChart(data) {
        const canvas = document.getElementById('envelope-chart');
        const ctx = canvas.getContext('2d');
        canvas.width = canvas.clientWidth * 2; canvas.height = canvas.clientHeight * 2;
        ctx.scale(2, 2);
        const w = canvas.clientWidth, h = canvas.clientHeight;
        ctx.clearRect(0, 0, w, h);

        const envData = data.envelope_data || [];
        if (envData.length < 2) { ctx.fillStyle = '#64748b'; ctx.font = '11px sans-serif'; ctx.textAlign = 'center'; ctx.fillText('暂无包络谱数据', w / 2, h / 2); return; }

        const padL = 40, padR = 10, padT = 10, padB = 20;
        const plotW = w - padL - padR, plotH = h - padT - padB;
        const maxVal = Math.max(...envData) || 1;

        ctx.strokeStyle = '#818cf8'; ctx.lineWidth = 1; ctx.beginPath();
        envData.forEach((v, i) => {
            const x = padL + (i / envData.length) * plotW;
            const y = padT + plotH - (v / maxVal) * plotH;
            if (i === 0) ctx.moveTo(x, y); else ctx.lineTo(x, y);
        });
        ctx.stroke();

        const grad = ctx.createLinearGradient(0, padT, 0, padT + plotH);
        grad.addColorStop(0, 'rgba(129,140,248,0.2)'); grad.addColorStop(1, 'rgba(129,140,248,0)');
        ctx.fillStyle = grad;
        ctx.lineTo(padL + plotW, padT + plotH); ctx.lineTo(padL, padT + plotH); ctx.fill();

        ctx.fillStyle = '#64748b'; ctx.font = '9px sans-serif'; ctx.textAlign = 'center';
        ctx.fillText('包络频率 (Hz)', w / 2, h - 2);
    }

    _showToast(alert) {
        const container = document.getElementById('toast-container');
        const toast = document.createElement('div');
        toast.className = `toast level${alert.alert_level || 1}`;
        toast.innerHTML = `<strong>${alert.alert_level === 2 ? '二级告警' : '一级告警'}</strong><br>PUMP-${alert.pump_id}: ${alert.message || ''}`;
        container.appendChild(toast);
        setTimeout(() => toast.remove(), 5000);
    }

    async _fetchInitialData() {
        try {
            const resp = await fetch(`${API_BASE}/api/pumps`);
            const pumps = await resp.json();
            pumps.forEach(p => { if (this.pumpData[p.pump_id]) Object.assign(this.pumpData[p.pump_id], p); });
            this._updateLeftPanel();
        } catch (e) {}

        for (let i = 1; i <= 4; i++) {
            try { const resp = await fetch(`${API_BASE}/api/pump/${i}/diagnosis`); const d = await resp.json(); if (d && this.pumpData[i]) this.pumpData[i].diagnosis = d; } catch (e) {}
            try { const resp = await fetch(`${API_BASE}/api/pump/${i}/prediction`); const p = await resp.json(); if (p && this.pumpData[i]) this.pumpData[i].prediction = p; } catch (e) {}
        }

        try { const resp = await fetch(`${API_BASE}/api/alerts`); this.alertList = await resp.json(); } catch (e) {}

        this._updateLeftPanel();
        this._updateDiagnosisPanel();
        this._updatePredictionPanel();
        this._updateAlertPanel();
        this._updateMaintenancePanel();
    }

    _startClock() {
        const update = () => { document.getElementById('clock').textContent = new Date().toLocaleString('zh-CN'); };
        update();
        setInterval(update, 1000);
    }
}
