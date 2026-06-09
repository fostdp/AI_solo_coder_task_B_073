import * as THREE from 'three';
import { OrbitControls } from 'three/addons/controls/OrbitControls.js';

const HEATMAP_LOD_DISTANCES = [10, 25];

export class Pump3DViewer {
    constructor(container) {
        this.container = container;
        this.scene = new THREE.Scene();
        this.scene.background = new THREE.Color(0x080c18);
        this.scene.fog = new THREE.FogExp2(0x080c18, 0.015);

        this.camera = new THREE.PerspectiveCamera(50, container.clientWidth / container.clientHeight, 0.1, 1000);
        this.camera.position.set(8, 6, 10);

        this.renderer = new THREE.WebGLRenderer({ antialias: true, alpha: true });
        this.renderer.setSize(container.clientWidth, container.clientHeight);
        this.renderer.setPixelRatio(window.devicePixelRatio);
        this.renderer.shadowMap.enabled = true;
        this.renderer.shadowMap.type = THREE.PCFSoftShadowMap;
        container.appendChild(this.renderer.domElement);

        this.controls = new OrbitControls(this.camera, this.renderer.domElement);
        this.controls.enableDamping = true;
        this.controls.dampingFactor = 0.05;
        this.controls.minDistance = 5;
        this.controls.maxDistance = 30;
        this.controls.target.set(0, 0, 0);

        this.raycaster = new THREE.Raycaster();
        this.mouse = new THREE.Vector2();

        this.pumpGroup = null;
        this.sensorMarkers = {};
        this.faultHighlights = {};
        this.heatmapTextures = {};
        this.heatmapLODGroup = null;

        this.selectedPump = 1;
        this.pumpData = {};
        this.onSensorClick = null;

        this._setupLights();
        this._setupGrid();
        this.buildPumpModel();
        this.buildSensorMarkers();

        this.renderer.domElement.addEventListener('click', (e) => this._onCanvasClick(e));
        window.addEventListener('resize', () => this._onWindowResize());
    }

    _setupLights() {
        this.scene.add(new THREE.AmbientLight(0x334466, 0.6));
        const dirLight = new THREE.DirectionalLight(0xffffff, 0.8);
        dirLight.position.set(10, 15, 10);
        dirLight.castShadow = true;
        this.scene.add(dirLight);
        const p1 = new THREE.PointLight(0x00d4ff, 0.5, 30);
        p1.position.set(-5, 3, 5);
        this.scene.add(p1);
        const p2 = new THREE.PointLight(0x818cf8, 0.3, 30);
        p2.position.set(5, -2, -5);
        this.scene.add(p2);
    }

    _setupGrid() {
        const grid = new THREE.GridHelper(30, 30, 0x1e3a5f, 0x0a1628);
        grid.position.y = -5;
        this.scene.add(grid);
    }

    buildPumpModel() {
        this.pumpGroup = new THREE.Group();

        const casingMat = new THREE.MeshPhongMaterial({ color: 0x2a3a5c, transparent: true, opacity: 0.35, side: THREE.DoubleSide, shininess: 80 });
        const metalMat = new THREE.MeshPhongMaterial({ color: 0x556677, shininess: 100 });
        const shaftMat = new THREE.MeshPhongMaterial({ color: 0x778899, shininess: 120 });
        const impellerMat = new THREE.MeshPhongMaterial({ color: 0x445566, shininess: 90 });
        const sealMat = new THREE.MeshPhongMaterial({ color: 0x3a5a3a, shininess: 60 });

        const casingOuter = new THREE.Mesh(new THREE.CylinderGeometry(2.5, 2.8, 7, 32, 1, true), casingMat);
        this.pumpGroup.add(casingOuter);
        const casingTop = new THREE.Mesh(new THREE.CylinderGeometry(2.5, 2.5, 0.15, 32), casingMat);
        casingTop.position.y = 3.5;
        this.pumpGroup.add(casingTop);
        const casingBottom = new THREE.Mesh(new THREE.CylinderGeometry(2.8, 2.8, 0.2, 32), casingMat);
        casingBottom.position.y = -3.6;
        this.pumpGroup.add(casingBottom);

        const shaft = new THREE.Mesh(new THREE.CylinderGeometry(0.3, 0.3, 9, 16), shaftMat);
        shaft.position.y = 0.5;
        this.pumpGroup.add(shaft);

        const motorHousing = new THREE.Mesh(new THREE.CylinderGeometry(1.5, 1.5, 3.5, 24, 1, true),
            new THREE.MeshPhongMaterial({ color: 0x3a4a6c, transparent: true, opacity: 0.4, shininess: 80 }));
        motorHousing.position.y = 4.5;
        this.pumpGroup.add(motorHousing);

        const motorTopCap = new THREE.Mesh(new THREE.CylinderGeometry(1.5, 1.5, 0.15, 24), metalMat);
        motorTopCap.position.y = 6.3;
        this.pumpGroup.add(motorTopCap);

        const statorRing = new THREE.Mesh(new THREE.CylinderGeometry(1.3, 1.3, 2.5, 24, 1, true),
            new THREE.MeshPhongMaterial({ color: 0x665544, transparent: true, opacity: 0.6 }));
        statorRing.position.y = 4.5;
        this.pumpGroup.add(statorRing);

        const rotorRing = new THREE.Mesh(new THREE.CylinderGeometry(0.6, 0.6, 2.5, 16),
            new THREE.MeshPhongMaterial({ color: 0x887766, transparent: true, opacity: 0.7 }));
        rotorRing.position.y = 4.5;
        this.pumpGroup.add(rotorRing);

        for (let i = 0; i < 6; i++) {
            const angle = (i / 6) * Math.PI * 2;
            const bladeGroup = new THREE.Group();
            const blade = new THREE.Mesh(new THREE.BoxGeometry(0.1, 0.8, 1.8), impellerMat);
            blade.position.set(Math.cos(angle) * 0.9, 0, Math.sin(angle) * 0.9);
            blade.rotation.y = -angle + Math.PI / 2;
            blade.rotation.x = 0.3;
            bladeGroup.add(blade);
            this.pumpGroup.add(bladeGroup);
        }

        const deBearing = new THREE.Mesh(new THREE.TorusGeometry(0.55, 0.12, 8, 24),
            new THREE.MeshPhongMaterial({ color: 0x889900, emissive: 0x222200 }));
        deBearing.position.y = -2.0;
        deBearing.rotation.x = Math.PI / 2;
        this.pumpGroup.add(deBearing);
        this.faultHighlights['bearing_de'] = deBearing;

        const ndeBearing = new THREE.Mesh(new THREE.TorusGeometry(0.55, 0.12, 8, 24),
            new THREE.MeshPhongMaterial({ color: 0x889900, emissive: 0x222200 }));
        ndeBearing.position.y = 2.5;
        ndeBearing.rotation.x = Math.PI / 2;
        this.pumpGroup.add(ndeBearing);
        this.faultHighlights['bearing_nde'] = ndeBearing;

        for (const bearingY of [-2.0, 2.5]) {
            for (let i = 0; i < 9; i++) {
                const angle = (i / 9) * Math.PI * 2;
                const roller = new THREE.Mesh(new THREE.SphereGeometry(0.05, 8, 8),
                    new THREE.MeshPhongMaterial({ color: 0xaaaa66 }));
                roller.position.set(Math.cos(angle) * 0.45, bearingY, Math.sin(angle) * 0.45);
                this.pumpGroup.add(roller);
            }
        }

        const sealRing1 = new THREE.Mesh(new THREE.TorusGeometry(0.4, 0.08, 8, 24), sealMat);
        sealRing1.position.y = -1.5;
        sealRing1.rotation.x = Math.PI / 2;
        this.pumpGroup.add(sealRing1);

        const sealRing2 = new THREE.Mesh(new THREE.TorusGeometry(0.4, 0.08, 8, 24), sealMat);
        sealRing2.position.y = -1.2;
        sealRing2.rotation.x = Math.PI / 2;
        this.pumpGroup.add(sealRing2);
        this.faultHighlights['seal'] = sealRing1;

        const flywheel = new THREE.Mesh(new THREE.CylinderGeometry(1.2, 1.2, 0.5, 32),
            new THREE.MeshPhongMaterial({ color: 0x445566, transparent: true, opacity: 0.7 }));
        flywheel.position.y = 7.0;
        this.pumpGroup.add(flywheel);

        const flywheelHub = new THREE.Mesh(new THREE.CylinderGeometry(0.35, 0.35, 0.6, 16), metalMat);
        flywheelHub.position.y = 7.0;
        this.pumpGroup.add(flywheelHub);

        const inlet = new THREE.Mesh(new THREE.CylinderGeometry(0.8, 0.8, 1.5, 16),
            new THREE.MeshPhongMaterial({ color: 0x3a5a6c, transparent: true, opacity: 0.5 }));
        inlet.position.set(-3.2, -1.5, 0);
        inlet.rotation.z = Math.PI / 2;
        this.pumpGroup.add(inlet);

        const outlet = new THREE.Mesh(new THREE.CylinderGeometry(0.8, 0.8, 1.5, 16),
            new THREE.MeshPhongMaterial({ color: 0x3a5a6c, transparent: true, opacity: 0.5 }));
        outlet.position.set(0, 1.5, -3.2);
        outlet.rotation.x = Math.PI / 2;
        this.pumpGroup.add(outlet);

        this._addHeatmapRing('bearing_de_heatmap', -2.0, 0.6);
        this._addHeatmapRing('bearing_nde_heatmap', 2.5, 0.6);
        this._addHeatmapRing('seal_heatmap', -1.35, 0.5);
        this._addHeatmapRing('motor_heatmap', 4.5, 1.4);
        this._addHeatmapRing('flywheel_heatmap', 7.0, 1.1);

        this.scene.add(this.pumpGroup);
    }

    _addHeatmapRing(name, y, radius) {
        if (!this.heatmapLODGroup) {
            this.heatmapLODGroup = new THREE.Group();
            this.heatmapLODGroup.userData.isLODGroup = true;
            this.pumpGroup.add(this.heatmapLODGroup);
        }

        const texSize = 32;
        const data = new Uint8Array(texSize * texSize * 4);
        for (let i = 0; i < data.length; i += 4) {
            data[i] = 0; data[i + 1] = 128; data[i + 2] = 0; data[i + 3] = 50;
        }

        const texture = new THREE.DataTexture(data, texSize, texSize, THREE.RGBAFormat, THREE.UnsignedByteType);
        texture.generateMipmaps = false;
        texture.minFilter = THREE.LinearFilter;
        texture.magFilter = THREE.LinearFilter;
        texture.wrapS = THREE.ClampToEdgeWrapping;
        texture.wrapT = THREE.ClampToEdgeWrapping;
        texture.needsUpdate = true;
        this.heatmapTextures[name] = texture;

        const lod = new THREE.LOD();

        const highGeo = new THREE.CylinderGeometry(radius + 0.05, radius + 0.05, 0.8, 32, 1, true);
        const highMat = new THREE.MeshBasicMaterial({ map: texture, transparent: true, opacity: 0.25, side: THREE.DoubleSide, blending: THREE.AdditiveBlending, depthWrite: false });
        const highMesh = new THREE.Mesh(highGeo, highMat);
        highMesh.position.y = y;
        highMesh.userData.isHeatmap = true;
        highMesh.userData.heatmapName = name;
        lod.addLevel(highMesh, HEATMAP_LOD_DISTANCES[0]);

        const lowGeo = new THREE.CylinderGeometry(radius + 0.05, radius + 0.05, 0.8, 12, 1, true);
        const lowMat = new THREE.MeshBasicMaterial({ map: texture, transparent: true, opacity: 0.2, side: THREE.DoubleSide, blending: THREE.AdditiveBlending, depthWrite: false });
        const lowMesh = new THREE.Mesh(lowGeo, lowMat);
        lowMesh.position.y = y;
        lod.addLevel(lowMesh, HEATMAP_LOD_DISTANCES[1]);

        lod.position.y = y;
        this.heatmapLODGroup.add(lod);
        this.faultHighlights[name] = { mesh: highMesh, lod, texture };
    }

    buildSensorMarkers() {
        Object.values(this.sensorMarkers).forEach(m => {
            this.pumpGroup.remove(m);
            if (m.userData.ring) this.pumpGroup.remove(m.userData.ring);
        });
        this.sensorMarkers = {};

        const positions = this._getSensorPositions();
        Object.entries(positions).forEach(([key, pos]) => {
            const geo = new THREE.SphereGeometry(0.1, 12, 12);
            const mat = new THREE.MeshPhongMaterial({ color: 0x00d4ff, emissive: 0x003344, shininess: 80, transparent: true, opacity: 0.9 });
            const sphere = new THREE.Mesh(geo, mat);
            sphere.position.set(pos.x, pos.y, pos.z);
            sphere.userData.isSensor = true;
            sphere.userData.sensorKey = key;
            sphere.userData.sensorId = pos.sensorId;
            sphere.userData.location = pos.location;
            sphere.userData.sensorType = pos.type;
            this.pumpGroup.add(sphere);
            this.sensorMarkers[key] = sphere;

            const ringGeo = new THREE.RingGeometry(0.13, 0.16, 16);
            const ringMat = new THREE.MeshBasicMaterial({ color: 0x00d4ff, side: THREE.DoubleSide, transparent: true, opacity: 0.5 });
            const ring = new THREE.Mesh(ringGeo, ringMat);
            ring.position.copy(sphere.position);
            ring.lookAt(this.camera.position);
            this.pumpGroup.add(ring);
            sphere.userData.ring = ring;
        });
    }

    _getSensorPositions() {
        const positions = {};
        const base = (this.selectedPump - 1) * 60;
        let id;

        [1,2,3,4,5,6].forEach((_, i) => {
            const angle = (i / 6) * Math.PI * 2;
            id = base + _;
            positions[`bearing_de_vib_${_}`] = { x: Math.cos(angle) * 0.85, y: -2.0, z: Math.sin(angle) * 0.85, sensorId: id, location: 'bearing_de', type: 'vibration' };
        });
        [1,2,3].forEach(n => {
            const angle = (n / 3) * Math.PI * 2;
            positions[`bearing_de_temp_${n}`] = { x: Math.cos(angle) * 1.1, y: -1.8, z: Math.sin(angle) * 1.1, sensorId: base + 24 + n, location: 'bearing_de', type: 'temperature' };
        });
        [1,2].forEach(n => {
            const angle = (n / 2) * Math.PI * 2;
            positions[`bearing_de_disp_${n}`] = { x: Math.cos(angle) * 0.65, y: -2.2, z: Math.sin(angle) * 0.65, sensorId: base + 40 + n, location: 'bearing_de', type: 'displacement' };
        });
        [7,8,9,10,11,12].forEach((_, i) => {
            const angle = (i / 6) * Math.PI * 2;
            positions[`bearing_nde_vib_${_}`] = { x: Math.cos(angle) * 0.85, y: 2.5, z: Math.sin(angle) * 0.85, sensorId: base + _, location: 'bearing_nde', type: 'vibration' };
        });
        [4,5,6].forEach((n, i) => {
            const angle = (i / 3) * Math.PI * 2;
            positions[`bearing_nde_temp_${n}`] = { x: Math.cos(angle) * 1.1, y: 2.7, z: Math.sin(angle) * 1.1, sensorId: base + 24 + n, location: 'bearing_nde', type: 'temperature' };
        });
        [3,4].forEach((n, i) => {
            const angle = (i / 2) * Math.PI * 2;
            positions[`bearing_nde_disp_${n}`] = { x: Math.cos(angle) * 0.65, y: 2.3, z: Math.sin(angle) * 0.65, sensorId: base + 40 + n, location: 'bearing_nde', type: 'displacement' };
        });
        [13,14,15,16].forEach((n, i) => {
            const angle = (i / 4) * Math.PI * 2 + Math.PI / 4;
            positions[`seal_vib_${n}`] = { x: Math.cos(angle) * 0.55, y: -1.35, z: Math.sin(angle) * 0.55, sensorId: base + n, location: 'seal', type: 'vibration' };
        });
        [7,8].forEach((n, i) => {
            const angle = (i / 2) * Math.PI * 2;
            positions[`seal_temp_${n}`] = { x: Math.cos(angle) * 0.6, y: -1.5, z: Math.sin(angle) * 0.6, sensorId: base + 24 + n, location: 'seal', type: 'temperature' };
        });
        [5,6].forEach((n, i) => {
            const angle = (i / 2) * Math.PI * 2 + Math.PI / 2;
            positions[`seal_disp_${n}`] = { x: Math.cos(angle) * 0.5, y: -1.2, z: Math.sin(angle) * 0.5, sensorId: base + 40 + n, location: 'seal', type: 'displacement' };
        });
        [17,18,19,20,21,22].forEach((n, i) => {
            const angle = (i / 6) * Math.PI * 2;
            positions[`motor_vib_${n}`] = { x: Math.cos(angle) * 1.6, y: 4.5 + (i % 2) * 0.8, z: Math.sin(angle) * 1.6, sensorId: base + n, location: 'motor', type: 'vibration' };
        });
        [9,10,11,12,13].forEach((n, i) => {
            const angle = (i / 5) * Math.PI * 2;
            positions[`motor_temp_${n}`] = { x: Math.cos(angle) * 1.4, y: 4.0 + i * 0.3, z: Math.sin(angle) * 1.4, sensorId: base + 24 + n, location: 'motor', type: 'temperature' };
        });
        [1,2,3,4,5,6,7,8].forEach((n, i) => {
            const angle = (i / 8) * Math.PI * 2;
            positions[`motor_current_${n}`] = { x: Math.cos(angle) * 1.55, y: 5.5, z: Math.sin(angle) * 1.55, sensorId: base + 52 + n, location: 'motor', type: 'current' };
        });
        [23,24,25,26].forEach((n, i) => {
            const angle = (i / 4) * Math.PI * 2 + Math.PI / 4;
            positions[`flywheel_vib_${n}`] = { x: Math.cos(angle) * 1.3, y: 7.0, z: Math.sin(angle) * 1.3, sensorId: base + n, location: 'flywheel', type: 'vibration' };
        });
        [14,15].forEach((n, i) => {
            const angle = (i / 2) * Math.PI * 2;
            positions[`flywheel_temp_${n}`] = { x: Math.cos(angle) * 1.25, y: 7.2, z: Math.sin(angle) * 1.25, sensorId: base + 24 + n, location: 'flywheel', type: 'temperature' };
        });
        [7,8].forEach((n, i) => {
            const angle = (i / 2) * Math.PI * 2;
            positions[`flywheel_disp_${n}`] = { x: Math.cos(angle) * 0.4, y: 6.8, z: Math.sin(angle) * 0.4, sensorId: base + 40 + n, location: 'flywheel', type: 'displacement' };
        });
        [27,28,29,30].forEach((n, i) => {
            positions[`shaft_vib_${n}`] = { x: (i % 2 === 0 ? 0.4 : -0.4), y: -0.5 + i * 0.5, z: 0, sensorId: base + n, location: 'shaft_impeller', type: 'vibration' };
        });
        positions['shaft_temp_16'] = { x: 0.35, y: 0, z: 0.35, sensorId: base + 24 + 16, location: 'shaft_impeller', type: 'temperature' };
        [1,2,3,4].forEach((n, i) => {
            positions[`shaft_speed_${n}`] = { x: 0, y: 5.0 + i * 0.3, z: 0.35, sensorId: base + 48 + n, location: 'shaft_impeller', type: 'speed' };
        });

        return positions;
    }

    updateSensorColors() {
        const readings = this.pumpData[this.selectedPump]?.latestReadings || {};
        const diagnosis = this.pumpData[this.selectedPump]?.diagnosis;
        const affectedSensors = diagnosis?.affected_sensors || [];

        Object.entries(this.sensorMarkers).forEach(([key, marker]) => {
            const sid = marker.userData.sensorId;
            const reading = readings[sid];
            let color = 0x00d4ff, emissive = 0x003344, opacity = 0.9;

            if (reading) {
                const anomaly = this._computeAnomaly(marker.userData.sensorType, reading.value);
                if (anomaly > 0.8) { color = 0xef4444; emissive = 0x441111; opacity = 1.0; }
                else if (anomaly > 0.5) { color = 0xf59e0b; emissive = 0x443300; opacity = 0.95; }
                else if (anomaly > 0.3) { color = 0xfbbf24; emissive = 0x332200; }
                else { color = 0x10b981; emissive = 0x003311; }
            }

            if (affectedSensors.includes(sid)) {
                const pulse = Math.sin(Date.now() * 0.008) * 0.5 + 0.5;
                marker.material.emissive.setHex(0xff0000);
                marker.material.emissiveIntensity = 0.5 + pulse * 0.5;
                marker.scale.setScalar(1.0 + pulse * 0.3);
            } else {
                marker.material.color.setHex(color);
                marker.material.emissive.setHex(emissive);
                marker.material.emissiveIntensity = 0.3;
                marker.scale.setScalar(1.0);
            }
            marker.material.opacity = opacity;

            if (marker.userData.ring) {
                marker.userData.ring.material.color.setHex(color);
                marker.userData.ring.material.opacity = 0.3;
                marker.userData.ring.lookAt(this.camera.position);
            }
        });
    }

    updateHeatmaps() {
        const readings = this.pumpData[this.selectedPump]?.latestReadings || {};
        const heatmapKeys = {
            'bearing_de_heatmap': 'bearing_de',
            'bearing_nde_heatmap': 'bearing_nde',
            'seal_heatmap': 'seal',
            'motor_heatmap': 'motor',
            'flywheel_heatmap': 'flywheel'
        };

        Object.entries(heatmapKeys).forEach(([hmKey, location]) => {
            const entry = this.faultHighlights[hmKey];
            if (!entry || !entry.texture) return;

            let maxTemp = 0, maxVib = 0;
            Object.values(readings).forEach(r => {
                if (r.location === location) {
                    if (r.sensor_type === 'temperature' || r.sensor_type === 2) maxTemp = Math.max(maxTemp, r.value);
                    if (r.sensor_type === 'vibration' || r.sensor_type === 1) maxVib = Math.max(maxVib, Math.abs(r.value));
                }
            });

            const intensity = Math.max(Math.min((maxTemp - 30) / 70, 1), Math.min(maxVib / 8, 1));
            const r = Math.floor(intensity * 255);
            const g = Math.floor((1 - intensity) * 0.8 * 255);

            const texture = entry.texture;
            const data = texture.image.data;
            for (let i = 0; i < data.length; i += 4) {
                data[i] = r; data[i + 1] = g; data[i + 2] = 0;
                data[i + 3] = Math.floor((0.15 + intensity * 0.35) * 255);
            }
            texture.needsUpdate = true;
            entry.mesh.material.opacity = 0.15 + intensity * 0.35;
        });

        const diagnosis = this.pumpData[this.selectedPump]?.diagnosis;
        if (diagnosis && diagnosis.fault_type !== 'normal') {
            const locMap = { inner_race: 'bearing_de', outer_race: 'bearing_de', rolling_element: 'bearing_de', seal_failure: 'seal' };
            const hmKey = (locMap[diagnosis.fault_type] || 'bearing_de') + '_heatmap';
            const entry = this.faultHighlights[hmKey];
            if (entry && entry.texture) {
                const pulse = Math.sin(Date.now() * 0.006) * 0.5 + 0.5;
                const data = entry.texture.image.data;
                for (let i = 0; i < data.length; i += 4) {
                    data[i] = 255; data[i + 1] = Math.floor(pulse * 51); data[i + 2] = 0;
                    data[i + 3] = Math.floor((0.4 + pulse * 0.3) * 255);
                }
                entry.texture.needsUpdate = true;
                entry.mesh.material.opacity = 0.4 + pulse * 0.3;
            }
        }

        if (this.heatmapLODGroup) {
            this.heatmapLODGroup.children.forEach(lod => { if (lod.isLOD) lod.update(this.camera); });
        }
    }

    _computeAnomaly(type, value) {
        const thresholds = {
            vibration: { normal: 1.0, warning: 3.5, danger: 7.1 },
            temperature: { normal: 45, warning: 65, danger: 85 },
            displacement: { normal: 0.05, warning: 0.15, danger: 0.3 },
            speed: { normal: 1490, warning: 1510, danger: 1550 },
            current: { normal: 85, warning: 100, danger: 120 }
        };
        const t = thresholds[type] || thresholds.vibration;
        const absVal = Math.abs(value);
        if (absVal >= t.danger) return 1.0;
        if (absVal >= t.warning) return 0.5 + 0.5 * (absVal - t.warning) / (t.danger - t.warning);
        if (absVal >= t.normal) return 0.3 + 0.2 * (absVal - t.normal) / (t.warning - t.normal);
        return Math.min(absVal / t.normal * 0.3, 0.3);
    }

    _onCanvasClick(event) {
        const rect = this.container.getBoundingClientRect();
        this.mouse.x = ((event.clientX - rect.left) / rect.width) * 2 - 1;
        this.mouse.y = -((event.clientY - rect.top) / rect.height) * 2 + 1;

        this.raycaster.setFromCamera(this.mouse, this.camera);
        const intersects = this.raycaster.intersectObjects(this.pumpGroup.children, false);

        for (const hit of intersects) {
            if (hit.object.userData.isSensor) {
                if (this.onSensorClick) this.onSensorClick(hit.object.userData);
                return;
            }
        }
    }

    _onWindowResize() {
        this.camera.aspect = this.container.clientWidth / this.container.clientHeight;
        this.camera.updateProjectionMatrix();
        this.renderer.setSize(this.container.clientWidth, this.container.clientHeight);
    }

    selectPump(id) {
        this.selectedPump = id;
        this.buildSensorMarkers();
    }

    render() {
        this.controls.update();
        this.updateSensorColors();
        this.updateHeatmaps();
        this.renderer.render(this.scene, this.camera);
    }

    animate() {
        requestAnimationFrame(() => this.animate());
        this.render();
    }
}
