import { Pump3DViewer } from './pump_3d_viewer.js';
import { DiagnosisPanel } from './diagnosis_panel.js';

const container = document.getElementById('three-container');
const viewer = new Pump3DViewer(container);
const panel = new DiagnosisPanel(viewer);

viewer.animate();

window.closeSensorDetail = function() {
    panel._closeSensorDetail();
};
