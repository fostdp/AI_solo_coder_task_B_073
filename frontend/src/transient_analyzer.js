export class TransientAnalyzerPanel {
    constructor() {
        this.transientData = {};
        this.selectedPump = 1;
    }

    updateTransient(data) {
        if (data.pump_id) this.transientData[data.pump_id] = data;
    }

    selectPump(pumpId) {
        this.selectedPump = pumpId;
    }

    renderWaterfall(container) {
        container.innerHTML = '';
        const data = this.transientData[this.selectedPump];
        if (!data || !data.spectrogram_data || data.spectrogram_data.length === 0) {
            container.innerHTML = '<div style="color:#888;text-align:center;padding:10px">等待瞬态分析数据...</div>';
            return;
        }

        const canvas = document.createElement('canvas');
        canvas.width = container.clientWidth || 500;
        canvas.height = 280;
        container.appendChild(canvas);

        const ctx = canvas.getContext('2d');
        const W = canvas.width, H = canvas.height;
        const rows = data.spectrogram_rows || 1;
        const cols = data.spectrogram_cols || 1;
        const imgData = ctx.createImageData(cols, rows);
        const specData = data.spectrogram_data;
        let maxVal = 0;
        for (let i = 0; i < specData.length; i++) maxVal = Math.max(maxVal, Math.abs(specData[i]));

        for (let r = 0; r < rows; r++) {
            for (let c = 0; c < cols; c++) {
                const idx = r * cols + c;
                const val = specData[idx] || 0;
                const norm = maxVal > 0 ? val / maxVal : 0;
                const px = (r * cols + c) * 4;
                if (norm < 0.25) {
                    imgData.data[px] = 0; imgData.data[px+1] = 0; imgData.data[px+2] = Math.round(norm * 4 * 255);
                } else if (norm < 0.5) {
                    imgData.data[px] = 0; imgData.data[px+1] = Math.round((norm - 0.25) * 4 * 255); imgData.data[px+2] = 255;
                } else if (norm < 0.75) {
                    imgData.data[px] = Math.round((norm - 0.5) * 4 * 255); imgData.data[px+1] = 255; imgData.data[px+2] = Math.round((1 - (norm - 0.5) * 4) * 255);
                } else {
                    imgData.data[px] = 255; imgData.data[px+1] = Math.round((1 - (norm - 0.75) * 4) * 255); imgData.data[px+2] = 0;
                }
                imgData.data[px+3] = 255;
            }
        }

        const tempCanvas = document.createElement('canvas');
        tempCanvas.width = cols; tempCanvas.height = rows;
        tempCanvas.getContext('2d').putImageData(imgData, 0, 0);
        ctx.drawImage(tempCanvas, 0, 0, W, H);

        ctx.fillStyle = '#fff';
        ctx.font = '11px sans-serif';
        ctx.fillText(`Phase: ${data.phase || '-'} | RPM: ${data.start_rpm || 0} → ${data.end_rpm || 0}`, 5, 15);
        ctx.fillText(`Duration: ${data.duration_ms || 0}ms`, 5, 30);

        if (data.critical_zones && data.critical_zones.length > 0) {
            let y = 50;
            ctx.fillStyle = '#ef4444';
            ctx.fillText('⚠ 临界转速区:', 5, y);
            y += 16;
            ctx.fillStyle = '#fbbf24';
            for (const z of data.critical_zones) {
                ctx.fillText(`  ${z.rpm_low || 0}-${z.rpm_high || 0} RPM: ${z.description || ''}`, 5, y);
                y += 16;
            }
        }
    }
}
