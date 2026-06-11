const API_BASE = window.location.protocol + '//' + window.location.hostname + ':8080';
const WS_URL = 'ws://' + window.location.hostname + ':8080/ws';

const FAULT_LABELS = { normal: '正常', inner_race: '内圈故障', outer_race: '外圈故障', rolling_element: '滚动体故障', seal_failure: '密封失效' };
const SEVERITY_LABELS = { none: '无', minor: '轻微', moderate: '中等', severe: '严重', critical: '危急' };
const PUMP_COLORS = ['#00d4ff', '#10b981', '#f59e0b', '#ef4444'];
const RADAR_DIMS = ['振动', '温度', 'RUL', '故障概率', '退化'];
const RADAR_KEYS = ['vibration_score', 'temperature_score', 'rul_score', 'fault_probability_score', 'degradation_score'];

import { MultiPumpComparePanel } from './multi_pump_compare.js';
import { AdaptiveThresholdPanel } from './adaptive_threshold.js';
import { TransientAnalyzerPanel } from './transient_analyzer.js';
import { SparePartsLinkerPanel } from './spare_parts_linker.js';

export class DiagnosisPanel {
    constructor(pump3dViewer) {
        this.viewer = pump3dViewer;
        this.ws = null;
        this.pumpData = {};
        this.alertList = [];
        this.selectedPump = 1;
        this.sensorDetailOpen = false;
        this.healthRanking = [];
        this.adaptiveThresholds = [];
        this.transientData = {};
        this.workInstructions = [];
        this.spareParts = [];
        this.knowledgeEntries = [];

        this.multiPumpCompare = new MultiPumpComparePanel();
        this.adaptiveThresholdPanel = new AdaptiveThresholdPanel();
        this.transientAnalyzerPanel = new TransientAnalyzerPanel();
        this.sparePartsLinkerPanel = new SparePartsLinkerPanel();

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
        this._initCollapsiblePanels();
        this._initKBTabs();
        this._fetchInitialData();
        this._startClock();
    }

    _initWebSocket() {
        const connect = () => {
            this.ws = new WebSocket(WS_URL);
            this.ws.onopen = () => {
                document.getElementById('ws-status').classList.add('online');
                document.getElementById('ws-status').classList.remove('offline');
                this.ws.send(JSON.stringify({ action: 'subscribe', topics: ['sensor_data', 'diagnosis', 'prediction', 'alert', 'health_ranking', 'adaptive_threshold', 'transient', 'work_instruction'] }));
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
        } else if (topic === 'health_ranking') {
            this.healthRanking = Array.isArray(data) ? data : [];
            this.multiPumpCompare.updateRanking(this.healthRanking);
            this.multiPumpCompare.updatePumpData(this.pumpData);
            this._updateRankingPanel();
            this._drawRadarChart();
        } else if (topic === 'adaptive_threshold') {
            const idx = this.adaptiveThresholds.findIndex(t => t.pump_id === data.pump_id && t.sensor_type === data.sensor_type && t.location === data.location);
            if (idx >= 0) this.adaptiveThresholds[idx] = data;
            else this.adaptiveThresholds.push(data);
            this.adaptiveThresholdPanel.updateThresholds(this.adaptiveThresholds);
            this._updateThresholdPanel();
        } else if (topic === 'transient') {
            if (data.pump_id) this.transientData[data.pump_id] = data;
            this.transientAnalyzerPanel.updateTransient(data);
            this._updateTransientPanel();
        } else if (topic === 'work_instruction') {
            this.workInstructions.unshift(data);
            if (this.workInstructions.length > 20) this.workInstructions.pop();
            this.sparePartsLinkerPanel.updateInstructions(data);
            this._updateInstructionsPanel();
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
        this._updateRankingPanel();
        this._updateThresholdPanel();
        this._updateTransientPanel();
    }

    _initCollapsiblePanels() {
        document.querySelectorAll('.panel-title[data-target]').forEach(title => {
            title.addEventListener('click', () => {
                const targetId = title.getAttribute('data-target');
                const content = document.getElementById(targetId);
                if (content) {
                    content.classList.toggle('collapsed');
                    title.classList.toggle('collapsed');
                }
            });
        });
    }

    _initKBTabs() {
        document.querySelectorAll('#kb-tabs .tab-btn').forEach(btn => {
            btn.addEventListener('click', () => {
                document.querySelectorAll('#kb-tabs .tab-btn').forEach(b => b.classList.remove('active'));
                btn.classList.add('active');
                const tab = btn.getAttribute('data-tab');
                document.getElementById('spares-panel').style.display = tab === 'spares' ? '' : 'none';
                document.getElementById('procedures-panel').style.display = tab === 'procedures' ? '' : 'none';
                document.getElementById('instructions-panel').style.display = tab === 'instructions' ? '' : 'none';
            });
        });
    }

    _selectPump(id) {
        this.selectedPump = id;
        this.transientAnalyzerPanel.selectPump(id);
        this.viewer.selectPump(id);
        document.querySelectorAll('.pump-btn').forEach((btn, i) => btn.classList.toggle('active', i + 1 === id));
        document.querySelectorAll('.pump-card').forEach((card, i) => card.classList.toggle('active', i + 1 === id));
        this._updateDiagnosisPanel();
        this._updatePredictionPanel();
        this._updateTransientPanel();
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

    _updateRankingPanel() {
        const list = document.getElementById('ranking-list');
        if (!list) return;
        if (!this.healthRanking.length) {
            list.innerHTML = '<div style="font-size:12px;color:var(--text-dim)">等待排行数据...</div>';
            return;
        }
        list.innerHTML = this.healthRanking.map(s => {
            const overallPct = Math.round(s.overall_score * 100);
            const overallColor = overallPct > 70 ? 'var(--success)' : overallPct > 40 ? 'var(--warn)' : 'var(--danger)';
            const rankClass = s.rank === 1 ? 'r1' : s.rank === 2 ? 'r2' : s.rank === 3 ? 'r3' : '';
            return `<div class="ranking-item">
                <div class="ranking-rank ${rankClass}">#${s.rank}</div>
                <div class="ranking-info">
                    <div class="ranking-name">PUMP-${s.pump_id} <span style="color:${overallColor};font-weight:600">${overallPct}%</span></div>
                    <div class="ranking-scores">
                        ${RADAR_KEYS.map((k, i) => `<div class="ranking-score"><span class="ranking-score-label">${RADAR_DIMS[i]}</span><span class="ranking-score-val">${Math.round(s[k] * 100)}</span></div>`).join('')}
                    </div>
                </div>
            </div>`;
        }).join('');
    }

    _drawRadarChart() {
        const canvas = document.getElementById('radar-chart');
        if (!canvas || !this.healthRanking.length) return;
        const ctx = canvas.getContext('2d');
        canvas.width = canvas.clientWidth * 2; canvas.height = canvas.clientHeight * 2;
        ctx.scale(2, 2);
        const w = canvas.clientWidth, h = canvas.clientHeight;
        ctx.clearRect(0, 0, w, h);

        const cx = w / 2, cy = h / 2;
        const maxR = Math.min(cx, cy) - 20;
        const n = RADAR_DIMS.length;
        const angleStep = (2 * Math.PI) / n;
        const startAngle = -Math.PI / 2;

        for (let ring = 1; ring <= 5; ring++) {
            const r = maxR * ring / 5;
            ctx.beginPath();
            for (let i = 0; i < n; i++) {
                const a = startAngle + i * angleStep;
                const x = cx + r * Math.cos(a), y = cy + r * Math.sin(a);
                if (i === 0) ctx.moveTo(x, y); else ctx.lineTo(x, y);
            }
            ctx.closePath();
            ctx.strokeStyle = ring === 5 ? '#1e3a5f' : '#0f1729';
            ctx.lineWidth = 0.5;
            ctx.stroke();
        }

        for (let i = 0; i < n; i++) {
            const a = startAngle + i * angleStep;
            ctx.beginPath();
            ctx.moveTo(cx, cy);
            ctx.lineTo(cx + maxR * Math.cos(a), cy + maxR * Math.sin(a));
            ctx.strokeStyle = '#1e3a5f';
            ctx.lineWidth = 0.5;
            ctx.stroke();
        }

        for (let i = 0; i < n; i++) {
            const a = startAngle + i * angleStep;
            const lx = cx + (maxR + 12) * Math.cos(a);
            const ly = cy + (maxR + 12) * Math.sin(a);
            ctx.fillStyle = '#64748b';
            ctx.font = '9px sans-serif';
            ctx.textAlign = 'center';
            ctx.textBaseline = 'middle';
            ctx.fillText(RADAR_DIMS[i], lx, ly);
        }

        this.healthRanking.forEach((s, idx) => {
            const color = PUMP_COLORS[s.pump_id - 1] || PUMP_COLORS[0];
            ctx.beginPath();
            for (let i = 0; i < n; i++) {
                const val = Math.max(0, Math.min(1, s[RADAR_KEYS[i]]));
                const a = startAngle + i * angleStep;
                const r = maxR * val;
                const x = cx + r * Math.cos(a), y = cy + r * Math.sin(a);
                if (i === 0) ctx.moveTo(x, y); else ctx.lineTo(x, y);
            }
            ctx.closePath();
            ctx.fillStyle = color.replace(')', ',0.1)').replace('rgb', 'rgba').replace('#', '');
            const hexToRgba = (hex, alpha) => {
                const r = parseInt(hex.slice(1, 3), 16), g = parseInt(hex.slice(3, 5), 16), b = parseInt(hex.slice(5, 7), 16);
                return `rgba(${r},${g},${b},${alpha})`;
            };
            ctx.fillStyle = hexToRgba(color, 0.1);
            ctx.fill();
            ctx.strokeStyle = color;
            ctx.lineWidth = 1.5;
            ctx.stroke();

            for (let i = 0; i < n; i++) {
                const val = Math.max(0, Math.min(1, s[RADAR_KEYS[i]]));
                const a = startAngle + i * angleStep;
                const r = maxR * val;
                ctx.beginPath();
                ctx.arc(cx + r * Math.cos(a), cy + r * Math.sin(a), 2, 0, 2 * Math.PI);
                ctx.fillStyle = color;
                ctx.fill();
            }
        });
    }

    _updateThresholdPanel() {
        const panel = document.getElementById('threshold-panel');
        if (!panel) return;
        if (!this.adaptiveThresholds.length) {
            panel.innerHTML = '<div style="font-size:12px;color:var(--text-dim)">等待自适应阈值数据...</div>';
            return;
        }

        const pumpThresholds = this.adaptiveThresholds.filter(t => t.pump_id === this.selectedPump);
        if (!pumpThresholds.length) {
            panel.innerHTML = '<div style="font-size:12px;color:var(--text-dim)">当前泵暂无阈值数据</div>';
            return;
        }

        panel.innerHTML = pumpThresholds.slice(0, 10).map(t => `
            <div class="threshold-item">
                <div class="th-header">
                    <span class="th-type">${t.sensor_type} - ${t.location}</span>
                    <span style="font-size:10px;color:var(--text-dim)">n=${t.sample_count || 0}</span>
                </div>
                <div class="th-values">
                    <span>基线: ${(t.baseline_mean || 0).toFixed(2)}</span>
                    <span class="th-warn">警告: ${(t.warning_threshold || 0).toFixed(2)}</span>
                    <span class="th-danger">危险: ${(t.danger_threshold || 0).toFixed(2)}</span>
                </div>
            </div>`).join('');
    }

    _updateTransientPanel() {
        const panel = document.getElementById('transient-panel');
        const data = this.transientData[this.selectedPump];
        if (!panel) return;
        if (!data || data.phase === 'none') {
            panel.innerHTML = '<div style="font-size:12px;color:var(--text-dim)">暂无瞬态分析数据（需检测到启停过程）</div>';
            this._drawWaterfallChart(null);
            return;
        }

        let html = `<div class="diagnosis-card">
            <div style="font-size:12px;margin-bottom:4px">PUMP-${this.selectedPump} 瞬态分析</div>
            <div class="pump-metrics">
                <div class="metric"><span class="metric-label">阶段:</span><span class="metric-value">${data.phase === 'acceleration' ? '加速' : data.phase === 'deceleration' ? '减速' : data.phase}</span></div>
                <div class="metric"><span class="metric-label">RPM:</span><span class="metric-value">${(data.start_rpm || 0).toFixed(0)}→${(data.end_rpm || 0).toFixed(0)}</span></div>
                <div class="metric"><span class="metric-label">时长:</span><span class="metric-value">${(data.duration_ms || 0).toFixed(0)}ms</span></div>
            </div>`;

        if (data.critical_zones && data.critical_zones.length > 0) {
            html += data.critical_zones.map(z => `
                <div class="critical-zone">
                    <div class="cz-title">⚠ 共振区 ${z.rpm_low?.toFixed(0)}-${z.rpm_high?.toFixed(0)} RPM</div>
                    <div class="cz-desc">${z.description || ''}</div>
                </div>`).join('');
        }
        html += '</div>';
        panel.innerHTML = html;
        this._drawWaterfallChart(data);
    }

    _drawWaterfallChart(data) {
        const canvas = document.getElementById('waterfall-chart');
        if (!canvas) return;
        const ctx = canvas.getContext('2d');
        canvas.width = canvas.clientWidth * 2; canvas.height = canvas.clientHeight * 2;
        ctx.scale(2, 2);
        const w = canvas.clientWidth, h = canvas.clientHeight;
        ctx.clearRect(0, 0, w, h);

        if (!data || !data.spectrogram_data || !data.spectrogram_rows || !data.spectrogram_cols) {
            ctx.fillStyle = '#64748b'; ctx.font = '11px sans-serif'; ctx.textAlign = 'center';
            ctx.fillText('暂无瀑布图数据', w / 2, h / 2);
            return;
        }

        const rows = data.spectrogram_rows, cols = data.spectrogram_cols;
        const sg = data.spectrogram_data;
        const padL = 45, padR = 10, padT = 15, padB = 25;
        const plotW = w - padL - padR, plotH = h - padT - padB;

        let maxVal = 0;
        for (let i = 0; i < sg.length; i++) if (sg[i] > maxVal) maxVal = sg[i];
        if (maxVal < 1e-10) maxVal = 1;

        const cellW = plotW / cols, cellH = plotH / rows;

        for (let r = 0; r < rows; r++) {
            for (let c = 0; c < cols; c++) {
                const val = sg[r * cols + c] / maxVal;
                const hue = 240 - val * 240;
                const light = 10 + val * 50;
                ctx.fillStyle = `hsl(${hue},80%,${light}%)`;
                ctx.fillRect(padL + c * cellW, padT + r * cellH, cellW + 0.5, cellH + 0.5);
            }
        }

        ctx.strokeStyle = '#1e3a5f'; ctx.lineWidth = 0.5;
        ctx.strokeRect(padL, padT, plotW, plotH);

        ctx.fillStyle = '#64748b'; ctx.font = '8px sans-serif'; ctx.textAlign = 'center';
        const nLabels = Math.min(5, cols);
        for (let i = 0; i <= nLabels; i++) {
            const x = padL + plotW * i / nLabels;
            const freq = (data.spectrogram_cols / 2) * i / nLabels;
            ctx.fillText(`${freq.toFixed(0)}`, x, h - 5);
        }
        ctx.fillText('频率', w / 2, h - 0);

        ctx.textAlign = 'right';
        const nYLabels = Math.min(4, rows);
        for (let i = 0; i <= nYLabels; i++) {
            const y = padT + plotH * i / nYLabels;
            const rpm = data.start_rpm + (data.end_rpm - data.start_rpm) * i / nYLabels;
            ctx.fillText(`${rpm.toFixed(0)}`, padL - 4, y + 3);
        }

        if (data.critical_zones) {
            data.critical_zones.forEach(z => {
                if (z.rpm_low != null && z.rpm_high != null && data.start_rpm != null && data.end_rpm != null) {
                    const rpmRange = data.end_rpm - data.start_rpm;
                    if (Math.abs(rpmRange) < 1) return;
                    const y1 = padT + plotH * (z.rpm_low - data.start_rpm) / rpmRange;
                    const y2 = padT + plotH * (z.rpm_high - data.start_rpm) / rpmRange;
                    ctx.fillStyle = 'rgba(239,68,68,0.15)';
                    ctx.fillRect(padL, Math.min(y1, y2), plotW, Math.abs(y2 - y1));
                    ctx.strokeStyle = 'rgba(239,68,68,0.6)'; ctx.lineWidth = 1;
                    ctx.setLineDash([4, 2]);
                    ctx.beginPath(); ctx.moveTo(padL, y1); ctx.lineTo(padL + plotW, y1); ctx.stroke();
                    ctx.beginPath(); ctx.moveTo(padL, y2); ctx.lineTo(padL + plotW, y2); ctx.stroke();
                    ctx.setLineDash([]);
                }
            });
        }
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

    async _updateSparesPanel() {
        const panel = document.getElementById('spares-panel');
        try {
            const diag = this.pumpData[this.selectedPump]?.diagnosis;
            let url = `${API_BASE}/api/spare-parts`;
            const faultMap = { inner_race: 1, outer_race: 2, rolling_element: 3, seal_failure: 4 };
            if (diag && faultMap[diag.fault_type]) {
                url += `?fault_type=${faultMap[diag.fault_type]}`;
            }
            const resp = await fetch(url);
            const parts = await resp.json();
            this.spareParts = parts;
            if (!parts.length) {
                panel.innerHTML = '<div style="font-size:12px;color:var(--text-dim)">暂无相关备件</div>';
                return;
            }
            panel.innerHTML = parts.map(sp => {
                const lowStock = sp.stock_quantity <= sp.min_quantity;
                return `<div class="spare-part-item ${lowStock ? 'low-stock' : ''}">
                    <div style="display:flex;justify-content:space-between">
                        <span style="font-weight:500;color:${lowStock ? 'var(--danger)' : 'var(--success)'}">${sp.name}</span>
                        <span style="font-size:10px">${sp.part_id}</span>
                    </div>
                    <div style="font-size:10px;color:var(--text-dim);margin-top:2px">规格: ${sp.spec}</div>
                    <div style="display:flex;justify-content:space-between;font-size:10px;margin-top:2px">
                        <span>库存: <span style="color:${lowStock ? 'var(--danger)' : 'var(--success)'};font-weight:600">${sp.stock_quantity}</span> / 最低: ${sp.min_quantity}</span>
                        <span>单价: ¥${sp.unit_price?.toFixed(0) || '-'}</span>
                    </div>
                    <div style="font-size:10px;color:var(--text-dim)">位置: ${sp.location || '-'}</div>
                </div>`;
            }).join('');
        } catch (e) {
            panel.innerHTML = '<div style="font-size:12px;color:var(--text-dim)">加载备件失败</div>';
        }
    }

    async _updateProceduresPanel() {
        const panel = document.getElementById('procedures-panel');
        try {
            const resp = await fetch(`${API_BASE}/api/knowledge-base`);
            const entries = await resp.json();
            this.knowledgeEntries = entries;
            if (!entries.length) {
                panel.innerHTML = '<div style="font-size:12px;color:var(--text-dim)">暂无知识库数据</div>';
                return;
            }
            panel.innerHTML = entries.filter(e => e.fault_type !== 'normal').map(ke => `
                <div class="kb-item">
                    <h5>${ke.title}</h5>
                    <div class="kb-procedure">${ke.procedure}</div>
                    <div class="kb-precautions">${ke.precautions}</div>
                    ${ke.historical_cases?.length ? `<div class="kb-cases">${ke.historical_cases.map(c => `<div>📋 ${c}</div>`).join('')}</div>` : ''}
                    <div style="font-size:10px;color:var(--text-dim);margin-top:4px">预计工时: ${ke.estimated_hours}h | 所需备件: ${ke.required_parts?.join(', ') || '无'}</div>
                </div>`).join('');
        } catch (e) {
            panel.innerHTML = '<div style="font-size:12px;color:var(--text-dim)">加载知识库失败</div>';
        }
    }

    _updateInstructionsPanel() {
        const panel = document.getElementById('instructions-panel');
        if (!this.workInstructions.length) {
            panel.innerHTML = '<div style="font-size:12px;color:var(--text-dim)">暂无作业指导书（故障诊断后自动生成）</div>';
            return;
        }
        panel.innerHTML = this.workInstructions.slice(0, 10).map(instr => `
            <div class="work-instr-item">
                <div class="wi-header">
                    <span class="wi-id">${instr.instruction_id?.substring(0, 8) || '-'}</span>
                    <span class="wi-priority p${instr.priority}">P${instr.priority}</span>
                </div>
                <div style="font-size:11px;margin:4px 0">${instr.fault_description || ''}</div>
                ${instr.required_spares?.length ? `<div style="font-size:10px;color:var(--text-dim)">备件: ${instr.required_spares.map(s => s.name).join(', ')}</div>` : ''}
                ${instr.knowledge?.procedure ? `<div style="font-size:10px;color:var(--text-dim);white-space:pre-line;max-height:80px;overflow-y:auto">${instr.knowledge.procedure.substring(0, 200)}</div>` : ''}
                ${instr.knowledge?.precautions ? `<div style="font-size:10px;color:var(--warn);white-space:pre-line;max-height:60px;overflow-y:auto">${instr.knowledge.precautions.substring(0, 150)}</div>` : ''}
                <div style="font-size:10px;color:var(--text-dim);margin-top:2px">PUMP-${instr.pump_id} | 预计: ${instr.knowledge?.estimated_hours || '?'}h</div>
            </div>`).join('');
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

        try {
            const resp = await fetch(`${API_BASE}/api/health-ranking`);
            this.healthRanking = await resp.json();
            this.multiPumpCompare.updateRanking(this.healthRanking);
            this.multiPumpCompare.updatePumpData(this.pumpData);
            this._updateRankingPanel();
            this._drawRadarChart();
        } catch (e) {}

        try {
            const resp = await fetch(`${API_BASE}/api/adaptive-thresholds`);
            this.adaptiveThresholds = await resp.json();
            this.adaptiveThresholdPanel.updateThresholds(this.adaptiveThresholds);
            this._updateThresholdPanel();
        } catch (e) {}

        for (let i = 1; i <= 4; i++) {
            try {
                const resp = await fetch(`${API_BASE}/api/pump/${i}/transient`);
                const d = await resp.json();
                if (d && d.phase !== 'none') this.transientData[i] = d;
            } catch (e) {}
        }
        this.transientAnalyzerPanel.selectPump(this.selectedPump);
        for (const [pid, td] of Object.entries(this.transientData)) {
            this.transientAnalyzerPanel.updateTransient(td);
        }
        this._updateTransientPanel();

        this._updateSparesPanel();
        this._updateProceduresPanel();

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
