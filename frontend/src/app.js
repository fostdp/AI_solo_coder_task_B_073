import * as THREE from 'three';
import { OrbitControls } from 'three/addons/controls/OrbitControls.js';

const API_BASE = window.location.protocol + '//' + window.location.hostname + ':8080';
const WS_URL = 'ws://' + window.location.hostname + ':8080/ws';

let ws = null;
let selectedPump = 1;
let pumpData = {};
let sensorMarkers = {};
let faultHighlights = {};
let threeScene, threeCamera, threeRenderer, orbitControls;
let pumpGroup;
let raycaster, mouse;
let animationId;
let alertList = [];
let sensorDetailOpen = false;

const PUMP_NAMES = ['PUMP-1', 'PUMP-2', 'PUMP-3', 'PUMP-4'];
const FAULT_NAMES = { 0: 'normal', 1: 'inner_race', 2: 'outer_race', 3: 'rolling_element', 4: 'seal_failure' };
const FAULT_LABELS = { normal: '正常', inner_race: '内圈故障', outer_race: '外圈故障', rolling_element: '滚动体故障', seal_failure: '密封失效' };
const SEVERITY_LABELS = { none: '无', minor: '轻微', moderate: '中等', severe: '严重', critical: '危急' };

function init() {
    initPumpData();
    initThreeJS();
    initWebSocket();
    initUI();
    updateClock();
    setInterval(updateClock, 1000);
    fetchInitialData();
    animate();
}

function initPumpData() {
    for (let i = 1; i <= 4; i++) {
        pumpData[i] = {
            pump_id: i, name: PUMP_NAMES[i - 1], status: 'unknown',
            health_index: 0, fault_type: 'normal', severity: 'none',
            rul_days: 0, last_update_ms: 0,
            diagnosis: null, prediction: null, latestReadings: {}
        };
    }
}

function initThreeJS() {
    const container = document.getElementById('three-container');
    threeScene = new THREE.Scene();
    threeScene.background = new THREE.Color(0x080c18);
    threeScene.fog = new THREE.FogExp2(0x080c18, 0.015);

    threeCamera = new THREE.PerspectiveCamera(50, container.clientWidth / container.clientHeight, 0.1, 1000);
    threeCamera.position.set(8, 6, 10);

    threeRenderer = new THREE.WebGLRenderer({ antialias: true, alpha: true });
    threeRenderer.setSize(container.clientWidth, container.clientHeight);
    threeRenderer.setPixelRatio(window.devicePixelRatio);
    threeRenderer.shadowMap.enabled = true;
    threeRenderer.shadowMap.type = THREE.PCFSoftShadowMap;
    container.appendChild(threeRenderer.domElement);

    orbitControls = new OrbitControls(threeCamera, threeRenderer.domElement);
    orbitControls.enableDamping = true;
    orbitControls.dampingFactor = 0.05;
    orbitControls.minDistance = 5;
    orbitControls.maxDistance = 30;
    orbitControls.target.set(0, 0, 0);

    const ambientLight = new THREE.AmbientLight(0x334466, 0.6);
    threeScene.add(ambientLight);

    const dirLight = new THREE.DirectionalLight(0xffffff, 0.8);
    dirLight.position.set(10, 15, 10);
    dirLight.castShadow = true;
    threeScene.add(dirLight);

    const pointLight1 = new THREE.PointLight(0x00d4ff, 0.5, 30);
    pointLight1.position.set(-5, 3, 5);
    threeScene.add(pointLight1);

    const pointLight2 = new THREE.PointLight(0x818cf8, 0.3, 30);
    pointLight2.position.set(5, -2, -5);
    threeScene.add(pointLight2);

    const gridHelper = new THREE.GridHelper(30, 30, 0x1e3a5f, 0x0a1628);
    gridHelper.position.y = -5;
    threeScene.add(gridHelper);

    raycaster = new THREE.Raycaster();
    mouse = new THREE.Vector2();

    buildPumpModel();
    buildSensorMarkers();

    threeRenderer.domElement.addEventListener('click', onCanvasClick);
    window.addEventListener('resize', onWindowResize);
}

function buildPumpModel() {
    pumpGroup = new THREE.Group();

    const casingMat = new THREE.MeshPhongMaterial({
        color: 0x2a3a5c, transparent: true, opacity: 0.35,
        side: THREE.DoubleSide, shininess: 80
    });
    const metalMat = new THREE.MeshPhongMaterial({ color: 0x556677, shininess: 100 });
    const shaftMat = new THREE.MeshPhongMaterial({ color: 0x778899, shininess: 120 });
    const impellerMat = new THREE.MeshPhongMaterial({ color: 0x445566, shininess: 90 });
    const sealMat = new THREE.MeshPhongMaterial({ color: 0x3a5a3a, shininess: 60 });

    const casingOuter = new THREE.Mesh(new THREE.CylinderGeometry(2.5, 2.8, 7, 32, 1, true), casingMat);
    casingOuter.position.y = 0;
    pumpGroup.add(casingOuter);

    const casingTop = new THREE.Mesh(new THREE.CylinderGeometry(2.5, 2.5, 0.15, 32), casingMat);
    casingTop.position.y = 3.5;
    pumpGroup.add(casingTop);

    const casingBottom = new THREE.Mesh(new THREE.CylinderGeometry(2.8, 2.8, 0.2, 32), casingMat);
    casingBottom.position.y = -3.6;
    pumpGroup.add(casingBottom);

    const shaft = new THREE.Mesh(new THREE.CylinderGeometry(0.3, 0.3, 9, 16), shaftMat);
    shaft.position.y = 0.5;
    pumpGroup.add(shaft);

    const motorHousing = new THREE.Mesh(
        new THREE.CylinderGeometry(1.5, 1.5, 3.5, 24, 1, true),
        new THREE.MeshPhongMaterial({ color: 0x3a4a6c, transparent: true, opacity: 0.4, shininess: 80 })
    );
    motorHousing.position.y = 4.5;
    pumpGroup.add(motorHousing);

    const motorTopCap = new THREE.Mesh(new THREE.CylinderGeometry(1.5, 1.5, 0.15, 24), metalMat);
    motorTopCap.position.y = 6.3;
    pumpGroup.add(motorTopCap);

    const statorRing = new THREE.Mesh(
        new THREE.CylinderGeometry(1.3, 1.3, 2.5, 24, 1, true),
        new THREE.MeshPhongMaterial({ color: 0x665544, transparent: true, opacity: 0.6 })
    );
    statorRing.position.y = 4.5;
    pumpGroup.add(statorRing);

    const rotorRing = new THREE.Mesh(
        new THREE.CylinderGeometry(0.6, 0.6, 2.5, 16),
        new THREE.MeshPhongMaterial({ color: 0x887766, transparent: true, opacity: 0.7 })
    );
    rotorRing.position.y = 4.5;
    pumpGroup.add(rotorRing);

    for (let i = 0; i < 6; i++) {
        const angle = (i / 6) * Math.PI * 2;
        const bladeGroup = new THREE.Group();
        const blade = new THREE.Mesh(
            new THREE.BoxGeometry(0.1, 0.8, 1.8),
            impellerMat
        );
        blade.position.set(Math.cos(angle) * 0.9, 0, Math.sin(angle) * 0.9);
        blade.rotation.y = -angle + Math.PI / 2;
        blade.rotation.x = 0.3;
        bladeGroup.add(blade);
        bladeGroup.position.y = 0;
        pumpGroup.add(bladeGroup);
    }

    const deBearingOuter = new THREE.Mesh(
        new THREE.TorusGeometry(0.55, 0.12, 8, 24),
        new THREE.MeshPhongMaterial({ color: 0x889900, emissive: 0x222200 })
    );
    deBearingOuter.position.y = -2.0;
    deBearingOuter.rotation.x = Math.PI / 2;
    pumpGroup.add(deBearingOuter);
    faultHighlights['bearing_de'] = deBearingOuter;

    const ndeBearingOuter = new THREE.Mesh(
        new THREE.TorusGeometry(0.55, 0.12, 8, 24),
        new THREE.MeshPhongMaterial({ color: 0x889900, emissive: 0x222200 })
    );
    ndeBearingOuter.position.y = 2.5;
    ndeBearingOuter.rotation.x = Math.PI / 2;
    pumpGroup.add(ndeBearingOuter);
    faultHighlights['bearing_nde'] = ndeBearingOuter;

    for (const bearingY of [-2.0, 2.5]) {
        for (let i = 0; i < 9; i++) {
            const angle = (i / 9) * Math.PI * 2;
            const roller = new THREE.Mesh(
                new THREE.SphereGeometry(0.05, 8, 8),
                new THREE.MeshPhongMaterial({ color: 0xaaaa66 })
            );
            roller.position.set(Math.cos(angle) * 0.45, bearingY, Math.sin(angle) * 0.45);
            pumpGroup.add(roller);
        }
    }

    const sealRing1 = new THREE.Mesh(
        new THREE.TorusGeometry(0.4, 0.08, 8, 24),
        sealMat
    );
    sealRing1.position.y = -1.5;
    sealRing1.rotation.x = Math.PI / 2;
    pumpGroup.add(sealRing1);

    const sealRing2 = new THREE.Mesh(
        new THREE.TorusGeometry(0.4, 0.08, 8, 24),
        sealMat
    );
    sealRing2.position.y = -1.2;
    sealRing2.rotation.x = Math.PI / 2;
    pumpGroup.add(sealRing2);
    faultHighlights['seal'] = sealRing1;

    const flywheel = new THREE.Mesh(
        new THREE.CylinderGeometry(1.2, 1.2, 0.5, 32),
        new THREE.MeshPhongMaterial({ color: 0x445566, transparent: true, opacity: 0.7 })
    );
    flywheel.position.y = 7.0;
    pumpGroup.add(flywheel);

    const flywheelHub = new THREE.Mesh(
        new THREE.CylinderGeometry(0.35, 0.35, 0.6, 16),
        metalMat
    );
    flywheelHub.position.y = 7.0;
    pumpGroup.add(flywheelHub);

    const inlet = new THREE.Mesh(
        new THREE.CylinderGeometry(0.8, 0.8, 1.5, 16),
        new THREE.MeshPhongMaterial({ color: 0x3a5a6c, transparent: true, opacity: 0.5 })
    );
    inlet.position.set(-3.2, -1.5, 0);
    inlet.rotation.z = Math.PI / 2;
    pumpGroup.add(inlet);

    const outlet = new THREE.Mesh(
        new THREE.CylinderGeometry(0.8, 0.8, 1.5, 16),
        new THREE.MeshPhongMaterial({ color: 0x3a5a6c, transparent: true, opacity: 0.5 })
    );
    outlet.position.set(0, 1.5, -3.2);
    outlet.rotation.x = Math.PI / 2;
    pumpGroup.add(outlet);

    addHeatmapRing('bearing_de_heatmap', -2.0, 0.6);
    addHeatmapRing('bearing_nde_heatmap', 2.5, 0.6);
    addHeatmapRing('seal_heatmap', -1.35, 0.5);
    addHeatmapRing('motor_heatmap', 4.5, 1.4);
    addHeatmapRing('flywheel_heatmap', 7.0, 1.1);

    threeScene.add(pumpGroup);
}

let heatmapTextures = {};
let heatmapLODGroup;
const HEATMAP_LOD_DISTANCES = [10, 25];

function addHeatmapRing(name, y, radius) {
    if (!heatmapLODGroup) {
        heatmapLODGroup = new THREE.Group();
        heatmapLODGroup.userData.isLODGroup = true;
        pumpGroup.add(heatmapLODGroup);
    }

    const texSize = 32;
    const data = new Uint8Array(texSize * texSize * 4);
    for (let i = 0; i < data.length; i += 4) {
        data[i] = 0; data[i+1] = 128; data[i+2] = 0; data[i+3] = 50;
    }

    const texture = new THREE.DataTexture(data, texSize, texSize,
        THREE.RGBAFormat, THREE.UnsignedByteType);
    texture.generateMipmaps = false;
    texture.minFilter = THREE.LinearFilter;
    texture.magFilter = THREE.LinearFilter;
    texture.wrapS = THREE.ClampToEdgeWrapping;
    texture.wrapT = THREE.ClampToEdgeWrapping;
    texture.needsUpdate = true;
    heatmapTextures[name] = texture;

    const lod = new THREE.LOD();

    const highGeo = new THREE.CylinderGeometry(radius + 0.05, radius + 0.05, 0.8, 32, 1, true);
    const highMat = new THREE.MeshBasicMaterial({
        map: texture, transparent: true, opacity: 0.25,
        side: THREE.DoubleSide, blending: THREE.AdditiveBlending,
        depthWrite: false
    });
    const highMesh = new THREE.Mesh(highGeo, highMat);
    highMesh.position.y = y;
    highMesh.userData.isHeatmap = true;
    highMesh.userData.heatmapName = name;
    highMesh.userData.lodLevel = 'high';
    lod.addLevel(highMesh, HEATMAP_LOD_DISTANCES[0]);

    const lowGeo = new THREE.CylinderGeometry(radius + 0.05, radius + 0.05, 0.8, 12, 1, true);
    const lowMat = new THREE.MeshBasicMaterial({
        map: texture, transparent: true, opacity: 0.2,
        side: THREE.DoubleSide, blending: THREE.AdditiveBlending,
        depthWrite: false
    });
    const lowMesh = new THREE.Mesh(lowGeo, lowMat);
    lowMesh.position.y = y;
    lowMesh.userData.isHeatmap = true;
    lowMesh.userData.heatmapName = name;
    lowMesh.userData.lodLevel = 'low';
    lod.addLevel(lowMesh, HEATMAP_LOD_DISTANCES[1]);

    lod.position.y = y;
    heatmapLODGroup.add(lod);
    faultHighlights[name] = { mesh: highMesh, lod: lod, texture: texture };
}

function buildSensorMarkers() {
    sensorMarkers = {};
    const sensorPositions = getSensorPositions();

    Object.entries(sensorPositions).forEach(([key, pos]) => {
        const geo = new THREE.SphereGeometry(0.1, 12, 12);
        const mat = new THREE.MeshPhongMaterial({
            color: 0x00d4ff, emissive: 0x003344, shininess: 80,
            transparent: true, opacity: 0.9
        });
        const sphere = new THREE.Mesh(geo, mat);
        sphere.position.set(pos.x, pos.y, pos.z);
        sphere.userData.isSensor = true;
        sphere.userData.sensorKey = key;
        sphere.userData.sensorId = pos.sensorId;
        sphere.userData.location = pos.location;
        sphere.userData.sensorType = pos.type;
        pumpGroup.add(sphere);
        sensorMarkers[key] = sphere;

        const ringGeo = new THREE.RingGeometry(0.13, 0.16, 16);
        const ringMat = new THREE.MeshBasicMaterial({
            color: 0x00d4ff, side: THREE.DoubleSide, transparent: true, opacity: 0.5
        });
        const ring = new THREE.Mesh(ringGeo, ringMat);
        ring.position.copy(sphere.position);
        ring.lookAt(threeCamera.position);
        pumpGroup.add(ring);
        sphere.userData.ring = ring;
    });
}

function getSensorPositions() {
    const positions = {};
    const base = (selectedPump - 1) * 60;
    let id = base;

    const bearingDeVib = [1,2,3,4,5,6];
    bearingDeVib.forEach((_, i) => {
        const angle = (i / 6) * Math.PI * 2;
        id = base + 0 + _;
        positions[`bearing_de_vib_${_}`] = {
            x: Math.cos(angle) * 0.85, y: -2.0, z: Math.sin(angle) * 0.85,
            sensorId: id, location: 'bearing_de', type: 'vibration'
        };
    });

    [1,2,3].forEach(n => {
        const angle = (n / 3) * Math.PI * 2;
        id = base + 24 + n;
        positions[`bearing_de_temp_${n}`] = {
            x: Math.cos(angle) * 1.1, y: -1.8, z: Math.sin(angle) * 1.1,
            sensorId: id, location: 'bearing_de', type: 'temperature'
        };
    });

    [1,2].forEach(n => {
        const angle = (n / 2) * Math.PI * 2;
        id = base + 40 + n;
        positions[`bearing_de_disp_${n}`] = {
            x: Math.cos(angle) * 0.65, y: -2.2, z: Math.sin(angle) * 0.65,
            sensorId: id, location: 'bearing_de', type: 'displacement'
        };
    });

    const bearingNdeVib = [7,8,9,10,11,12];
    bearingNdeVib.forEach((_, i) => {
        const angle = (i / 6) * Math.PI * 2;
        id = base + 0 + _;
        positions[`bearing_nde_vib_${_}`] = {
            x: Math.cos(angle) * 0.85, y: 2.5, z: Math.sin(angle) * 0.85,
            sensorId: id, location: 'bearing_nde', type: 'vibration'
        };
    });

    [4,5,6].forEach((n, i) => {
        const angle = (i / 3) * Math.PI * 2;
        id = base + 24 + n;
        positions[`bearing_nde_temp_${n}`] = {
            x: Math.cos(angle) * 1.1, y: 2.7, z: Math.sin(angle) * 1.1,
            sensorId: id, location: 'bearing_nde', type: 'temperature'
        };
    });

    [3,4].forEach((n, i) => {
        const angle = (i / 2) * Math.PI * 2;
        id = base + 40 + n;
        positions[`bearing_nde_disp_${n}`] = {
            x: Math.cos(angle) * 0.65, y: 2.3, z: Math.sin(angle) * 0.65,
            sensorId: id, location: 'bearing_nde', type: 'displacement'
        };
    });

    [13,14,15,16].forEach((n, i) => {
        const angle = (i / 4) * Math.PI * 2 + Math.PI / 4;
        id = base + 0 + n;
        positions[`seal_vib_${n}`] = {
            x: Math.cos(angle) * 0.55, y: -1.35, z: Math.sin(angle) * 0.55,
            sensorId: id, location: 'seal', type: 'vibration'
        };
    });

    [7,8].forEach((n, i) => {
        const angle = (i / 2) * Math.PI * 2;
        id = base + 24 + n;
        positions[`seal_temp_${n}`] = {
            x: Math.cos(angle) * 0.6, y: -1.5, z: Math.sin(angle) * 0.6,
            sensorId: id, location: 'seal', type: 'temperature'
        };
    });

    [5,6].forEach((n, i) => {
        const angle = (i / 2) * Math.PI * 2 + Math.PI / 2;
        id = base + 40 + n;
        positions[`seal_disp_${n}`] = {
            x: Math.cos(angle) * 0.5, y: -1.2, z: Math.sin(angle) * 0.5,
            sensorId: id, location: 'seal', type: 'displacement'
        };
    });

    [17,18,19,20,21,22].forEach((n, i) => {
        const angle = (i / 6) * Math.PI * 2;
        id = base + 0 + n;
        positions[`motor_vib_${n}`] = {
            x: Math.cos(angle) * 1.6, y: 4.5 + (i % 2) * 0.8, z: Math.sin(angle) * 1.6,
            sensorId: id, location: 'motor', type: 'vibration'
        };
    });

    [9,10,11,12,13].forEach((n, i) => {
        const angle = (i / 5) * Math.PI * 2;
        id = base + 24 + n;
        positions[`motor_temp_${n}`] = {
            x: Math.cos(angle) * 1.4, y: 4.0 + i * 0.3, z: Math.sin(angle) * 1.4,
            sensorId: id, location: 'motor', type: 'temperature'
        };
    });

    [1,2,3,4,5,6,7,8].forEach((n, i) => {
        const angle = (i / 8) * Math.PI * 2;
        id = base + 52 + n;
        positions[`motor_current_${n}`] = {
            x: Math.cos(angle) * 1.55, y: 5.5, z: Math.sin(angle) * 1.55,
            sensorId: id, location: 'motor', type: 'current'
        };
    });

    [23,24,25,26].forEach((n, i) => {
        const angle = (i / 4) * Math.PI * 2 + Math.PI / 4;
        id = base + 0 + n;
        positions[`flywheel_vib_${n}`] = {
            x: Math.cos(angle) * 1.3, y: 7.0, z: Math.sin(angle) * 1.3,
            sensorId: id, location: 'flywheel', type: 'vibration'
        };
    });

    [14,15].forEach((n, i) => {
        const angle = (i / 2) * Math.PI * 2;
        id = base + 24 + n;
        positions[`flywheel_temp_${n}`] = {
            x: Math.cos(angle) * 1.25, y: 7.2, z: Math.sin(angle) * 1.25,
            sensorId: id, location: 'flywheel', type: 'temperature'
        };
    });

    [7,8].forEach((n, i) => {
        const angle = (i / 2) * Math.PI * 2;
        id = base + 40 + n;
        positions[`flywheel_disp_${n}`] = {
            x: Math.cos(angle) * 0.4, y: 6.8, z: Math.sin(angle) * 0.4,
            sensorId: id, location: 'flywheel', type: 'displacement'
        };
    });

    [27,28,29,30].forEach((n, i) => {
        id = base + 0 + n;
        positions[`shaft_vib_${n}`] = {
            x: (i % 2 === 0 ? 0.4 : -0.4), y: -0.5 + i * 0.5, z: 0,
            sensorId: id, location: 'shaft_impeller', type: 'vibration'
        };
    });

    id = base + 24 + 16;
    positions[`shaft_temp_16`] = {
        x: 0.35, y: 0, z: 0.35,
        sensorId: id, location: 'shaft_impeller', type: 'temperature'
    };

    [1,2,3,4].forEach((n, i) => {
        id = base + 48 + n;
        positions[`shaft_speed_${n}`] = {
            x: 0, y: 5.0 + i * 0.3, z: 0.35,
            sensorId: id, location: 'shaft_impeller', type: 'speed'
        };
    });

    return positions;
}

function updateSensorColors() {
    const readings = pumpData[selectedPump]?.latestReadings || {};
    const diagnosis = pumpData[selectedPump]?.diagnosis;
    const affectedSensors = diagnosis?.affected_sensors || [];

    Object.entries(sensorMarkers).forEach(([key, marker]) => {
        const sid = marker.userData.sensorId;
        const reading = readings[sid];
        let color = 0x00d4ff;
        let emissive = 0x003344;
        let opacity = 0.9;

        if (reading) {
            const anomaly = computeAnomaly(marker.userData.sensorType, reading.value);
            if (anomaly > 0.8) {
                color = 0xef4444;
                emissive = 0x441111;
                opacity = 1.0;
            } else if (anomaly > 0.5) {
                color = 0xf59e0b;
                emissive = 0x443300;
                opacity = 0.95;
            } else if (anomaly > 0.3) {
                color = 0xfbbf24;
                emissive = 0x332200;
            } else {
                color = 0x10b981;
                emissive = 0x003311;
            }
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
            marker.userData.ring.lookAt(threeCamera.position);
        }
    });
}

function updateHeatmaps() {
    const readings = pumpData[selectedPump]?.latestReadings || {};
    const heatmapKeys = {
        'bearing_de_heatmap': 'bearing_de',
        'bearing_nde_heatmap': 'bearing_nde',
        'seal_heatmap': 'seal',
        'motor_heatmap': 'motor',
        'flywheel_heatmap': 'flywheel'
    };

    Object.entries(heatmapKeys).forEach(([hmKey, location]) => {
        const entry = faultHighlights[hmKey];
        if (!entry || !entry.texture) return;

        let maxTemp = 0;
        let maxVib = 0;
        Object.values(readings).forEach(r => {
            if (r.location === location) {
                if (r.sensor_type === 'temperature' || r.sensor_type === 2) maxTemp = Math.max(maxTemp, r.value);
                if (r.sensor_type === 'vibration' || r.sensor_type === 1) maxVib = Math.max(maxVib, Math.abs(r.value));
            }
        });

        const tempNorm = Math.min(Math.max((maxTemp - 30) / 70, 0), 1);
        const vibNorm = Math.min(maxVib / 8, 1);
        const intensity = Math.max(tempNorm, vibNorm);

        const r = Math.floor(intensity * 255);
        const g = Math.floor((1 - intensity) * 0.8 * 255);
        const b = 0;

        const texture = entry.texture;
        const data = texture.image.data;
        const texSize = texture.image.width;
        for (let i = 0; i < data.length; i += 4) {
            data[i] = r;
            data[i + 1] = g;
            data[i + 2] = b;
            data[i + 3] = Math.floor((0.15 + intensity * 0.35) * 255);
        }
        texture.needsUpdate = true;

        entry.mesh.material.opacity = 0.15 + intensity * 0.35;
    });

    const diagnosis = pumpData[selectedPump]?.diagnosis;
    if (diagnosis && diagnosis.fault_type !== 'normal') {
        const locMap = {
            inner_race: 'bearing_de',
            outer_race: 'bearing_de',
            rolling_element: 'bearing_de',
            seal_failure: 'seal'
        };
        const faultLoc = locMap[diagnosis.fault_type] || 'bearing_de';
        const hmKey = faultLoc + '_heatmap';
        const entry = faultHighlights[hmKey];
        if (entry && entry.texture) {
            const pulse = Math.sin(Date.now() * 0.006) * 0.5 + 0.5;
            const data = entry.texture.image.data;
            for (let i = 0; i < data.length; i += 4) {
                data[i] = 255;
                data[i + 1] = Math.floor(pulse * 51);
                data[i + 2] = 0;
                data[i + 3] = Math.floor((0.4 + pulse * 0.3) * 255);
            }
            entry.texture.needsUpdate = true;
            entry.mesh.material.opacity = 0.4 + pulse * 0.3;
        }
    }

    if (heatmapLODGroup) {
        heatmapLODGroup.children.forEach(lod => {
            if (lod.isLOD) {
                lod.update(threeCamera);
            }
        });
    }
}

function computeAnomaly(type, value) {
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

function onCanvasClick(event) {
    const container = document.getElementById('three-container');
    const rect = container.getBoundingClientRect();
    mouse.x = ((event.clientX - rect.left) / rect.width) * 2 - 1;
    mouse.y = -((event.clientY - rect.top) / rect.height) * 2 + 1;

    raycaster.setFromCamera(mouse, threeCamera);
    const intersects = raycaster.intersectObjects(pumpGroup.children, false);

    for (const hit of intersects) {
        if (hit.object.userData.isSensor) {
            openSensorDetail(hit.object.userData);
            return;
        }
    }
}

function openSensorDetail(sensorData) {
    sensorDetailOpen = true;
    const panel = document.getElementById('sensor-detail');
    panel.classList.add('open');

    const infoDiv = document.getElementById('sensor-info');
    infoDiv.innerHTML = `
        <h3>传感器 #${sensorData.sensorId}</h3>
        <div class="sensor-info-grid">
            <div><span class="metric-label">类型:</span>${sensorData.sensorType}</div>
            <div><span class="metric-label">位置:</span>${sensorData.location}</div>
            <div><span class="metric-label">泵号:</span>PUMP-${selectedPump}</div>
            <div><span class="metric-label">状态:</span><span style="color:var(--success)">在线</span></div>
        </div>
    `;

    fetchSensorTrend(sensorData.sensorId);
    fetchSensorSpectrum(sensorData.sensorId);
}

function closeSensorDetail() {
    sensorDetailOpen = false;
    document.getElementById('sensor-detail').classList.remove('open');
}

async function fetchSensorTrend(sensorId) {
    const now = Date.now();
    const oneHourAgo = now - 3600000;
    try {
        const resp = await fetch(`${API_BASE}/api/pump/${selectedPump}/data?sensor_id=${sensorId}&from=${oneHourAgo}&to=${now}`);
        const data = await resp.json();
        drawTrendChart(data);
    } catch (e) {
        drawTrendChart([]);
    }
}

async function fetchSensorSpectrum(sensorId) {
    try {
        const resp = await fetch(`${API_BASE}/api/pump/${selectedPump}/spectrum?sensor_id=${sensorId}`);
        const data = await resp.json();
        drawSpectrumChart(data);
        drawEnvelopeChart(data);
    } catch (e) {
        drawSpectrumChart({});
        drawEnvelopeChart({});
    }
}

function drawTrendChart(data) {
    const canvas = document.getElementById('trend-chart');
    const ctx = canvas.getContext('2d');
    canvas.width = canvas.clientWidth * 2;
    canvas.height = canvas.clientHeight * 2;
    ctx.scale(2, 2);
    const w = canvas.clientWidth, h = canvas.clientHeight;
    ctx.clearRect(0, 0, w, h);

    ctx.strokeStyle = '#1e3a5f';
    ctx.lineWidth = 0.5;
    for (let i = 0; i < 5; i++) {
        const y = 10 + (h - 20) * i / 4;
        ctx.beginPath(); ctx.moveTo(40, y); ctx.lineTo(w - 10, y); ctx.stroke();
    }

    if (data.length < 2) {
        ctx.fillStyle = '#64748b';
        ctx.font = '11px sans-serif';
        ctx.textAlign = 'center';
        ctx.fillText('暂无数据', w / 2, h / 2);
        return;
    }

    const values = data.map(d => d.value);
    const minV = Math.min(...values);
    const maxV = Math.max(...values);
    const range = maxV - minV || 1;
    const padL = 40, padR = 10, padT = 10, padB = 20;
    const plotW = w - padL - padR;
    const plotH = h - padT - padB;

    ctx.strokeStyle = '#00d4ff';
    ctx.lineWidth = 1.5;
    ctx.beginPath();
    data.forEach((d, i) => {
        const x = padL + (i / (data.length - 1)) * plotW;
        const y = padT + plotH - ((d.value - minV) / range) * plotH;
        if (i === 0) ctx.moveTo(x, y); else ctx.lineTo(x, y);
    });
    ctx.stroke();

    const grad = ctx.createLinearGradient(0, padT, 0, padT + plotH);
    grad.addColorStop(0, 'rgba(0,212,255,0.15)');
    grad.addColorStop(1, 'rgba(0,212,255,0)');
    ctx.fillStyle = grad;
    ctx.lineTo(padL + plotW, padT + plotH);
    ctx.lineTo(padL, padT + plotH);
    ctx.fill();

    ctx.fillStyle = '#64748b';
    ctx.font = '9px sans-serif';
    ctx.textAlign = 'right';
    for (let i = 0; i < 5; i++) {
        const val = minV + range * (4 - i) / 4;
        ctx.fillText(val.toFixed(2), padL - 4, padT + plotH * i / 4 + 3);
    }
}

function drawSpectrumChart(data) {
    const canvas = document.getElementById('spectrum-chart');
    const ctx = canvas.getContext('2d');
    canvas.width = canvas.clientWidth * 2;
    canvas.height = canvas.clientHeight * 2;
    ctx.scale(2, 2);
    const w = canvas.clientWidth, h = canvas.clientHeight;
    ctx.clearRect(0, 0, w, h);

    const fftData = data.fft_data || [];
    if (fftData.length < 2) {
        ctx.fillStyle = '#64748b'; ctx.font = '11px sans-serif';
        ctx.textAlign = 'center'; ctx.fillText('暂无频谱数据', w / 2, h / 2);
        return;
    }

    const padL = 40, padR = 10, padT = 10, padB = 20;
    const plotW = w - padL - padR, plotH = h - padT - padB;
    const maxVal = Math.max(...fftData) || 1;

    ctx.strokeStyle = '#1e3a5f'; ctx.lineWidth = 0.5;
    for (let i = 0; i < 5; i++) {
        const y = padT + plotH * i / 4;
        ctx.beginPath(); ctx.moveTo(padL, y); ctx.lineTo(w - padR, y); ctx.stroke();
    }

    const barW = Math.max(plotW / fftData.length, 1);
    for (let i = 0; i < fftData.length; i++) {
        const x = padL + (i / fftData.length) * plotW;
        const barH = (fftData[i] / maxVal) * plotH;
        const ratio = fftData[i] / maxVal;
        const r = ratio, g = (1 - ratio) * 0.8, b = 0.2;
        ctx.fillStyle = `rgb(${Math.floor(r * 255)},${Math.floor(g * 180)},${Math.floor(b * 255)})`;
        ctx.fillRect(x, padT + plotH - barH, barW, barH);
    }

    ctx.fillStyle = '#64748b'; ctx.font = '9px sans-serif'; ctx.textAlign = 'right';
    ctx.fillText('0', padL - 4, padT + plotH + 3);
    ctx.fillText((fftData.length / 2).toString(), w - padR, padT + plotH + 3);
    ctx.textAlign = 'center';
    ctx.fillText('频率 (Hz)', w / 2, h - 2);
}

function drawEnvelopeChart(data) {
    const canvas = document.getElementById('envelope-chart');
    const ctx = canvas.getContext('2d');
    canvas.width = canvas.clientWidth * 2;
    canvas.height = canvas.clientHeight * 2;
    ctx.scale(2, 2);
    const w = canvas.clientWidth, h = canvas.clientHeight;
    ctx.clearRect(0, 0, w, h);

    const envData = data.envelope_data || [];
    if (envData.length < 2) {
        ctx.fillStyle = '#64748b'; ctx.font = '11px sans-serif';
        ctx.textAlign = 'center'; ctx.fillText('暂无包络谱数据', w / 2, h / 2);
        return;
    }

    const padL = 40, padR = 10, padT = 10, padB = 20;
    const plotW = w - padL - padR, plotH = h - padT - padB;
    const maxVal = Math.max(...envData) || 1;

    ctx.strokeStyle = '#818cf8'; ctx.lineWidth = 1;
    ctx.beginPath();
    envData.forEach((v, i) => {
        const x = padL + (i / envData.length) * plotW;
        const y = padT + plotH - (v / maxVal) * plotH;
        if (i === 0) ctx.moveTo(x, y); else ctx.lineTo(x, y);
    });
    ctx.stroke();

    const grad = ctx.createLinearGradient(0, padT, 0, padT + plotH);
    grad.addColorStop(0, 'rgba(129,140,248,0.2)');
    grad.addColorStop(1, 'rgba(129,140,248,0)');
    ctx.fillStyle = grad;
    ctx.lineTo(padL + plotW, padT + plotH);
    ctx.lineTo(padL, padT + plotH);
    ctx.fill();

    ctx.fillStyle = '#64748b'; ctx.font = '9px sans-serif'; ctx.textAlign = 'center';
    ctx.fillText('包络频率 (Hz)', w / 2, h - 2);
}

function initWebSocket() {
    const connect = () => {
        ws = new WebSocket(WS_URL);
        ws.onopen = () => {
            document.getElementById('ws-status').classList.add('online');
            document.getElementById('ws-status').classList.remove('offline');
            ws.send(JSON.stringify({ action: 'subscribe', topics: ['sensor_data', 'diagnosis', 'prediction', 'alert'] }));
        };
        ws.onclose = () => {
            document.getElementById('ws-status').classList.remove('online');
            document.getElementById('ws-status').classList.add('offline');
            setTimeout(connect, 3000);
        };
        ws.onerror = () => { ws.close(); };
        ws.onmessage = (event) => {
            try {
                const msg = JSON.parse(event.data);
                handleWSMessage(msg);
            } catch (e) {}
        };
    };
    connect();
}

function handleWSMessage(msg) {
    const topic = msg.topic;
    const data = msg.data;
    if (!data) return;

    if (topic === 'sensor_data') {
        const pid = data.pump_id;
        if (data.readings) {
            data.readings.forEach(r => {
                if (!pumpData[pid]) return;
                pumpData[pid].latestReadings[r.sensor_id] = r;
            });
        }
        if (pid === selectedPump) {
            updateSensorColors();
            updateHeatmaps();
        }
    } else if (topic === 'diagnosis') {
        const pid = data.pump_id;
        if (pumpData[pid]) {
            pumpData[pid].diagnosis = data;
            pumpData[pid].fault_type = data.fault_type;
            pumpData[pid].severity = data.severity;
            if (data.severity === 'critical') pumpData[pid].status = 'critical';
            else if (data.severity === 'severe' || data.severity === 'moderate') pumpData[pid].status = 'warning';
            else if (data.fault_type !== 'normal') pumpData[pid].status = 'degraded';
            else pumpData[pid].status = 'normal';
        }
        if (pid === selectedPump) {
            updateSensorColors();
            updateHeatmaps();
        }
        updateLeftPanel();
        updateDiagnosisPanel();
    } else if (topic === 'prediction') {
        const pid = data.pump_id;
        if (pumpData[pid]) {
            pumpData[pid].prediction = data;
            pumpData[pid].health_index = data.health_index;
            pumpData[pid].rul_days = data.rul_days;
        }
        updateLeftPanel();
        updatePredictionPanel();
    } else if (topic === 'alert') {
        alertList.unshift(data);
        if (alertList.length > 50) alertList.pop();
        showToast(data);
        updateAlertPanel();
    }
}

function initUI() {
    const selector = document.getElementById('pump-selector');
    for (let i = 1; i <= 4; i++) {
        const btn = document.createElement('button');
        btn.className = 'pump-btn' + (i === 1 ? ' active' : '');
        btn.textContent = `PUMP-${i}`;
        btn.onclick = () => selectPump(i);
        selector.appendChild(btn);
    }
    updateLeftPanel();
    updateDiagnosisPanel();
    updatePredictionPanel();
    updateAlertPanel();
    updateMaintenancePanel();
}

function selectPump(id) {
    selectedPump = id;
    document.querySelectorAll('.pump-btn').forEach((btn, i) => {
        btn.classList.toggle('active', i + 1 === id);
    });
    document.querySelectorAll('.pump-card').forEach((card, i) => {
        card.classList.toggle('active', i + 1 === id);
    });
    rebuildSensorMarkers();
    updateSensorColors();
    updateHeatmaps();
    updateDiagnosisPanel();
    updatePredictionPanel();
    if (sensorDetailOpen) closeSensorDetail();
}

function rebuildSensorMarkers() {
    Object.values(sensorMarkers).forEach(marker => {
        pumpGroup.remove(marker);
        if (marker.userData.ring) pumpGroup.remove(marker.userData.ring);
    });
    buildSensorMarkers();
}

function updateLeftPanel() {
    const panel = document.getElementById('left-panel');
    panel.innerHTML = '';
    for (let i = 1; i <= 4; i++) {
        const p = pumpData[i];
        const healthPct = Math.round(p.health_index * 100);
        const rulPct = Math.min(Math.round(p.rul_days / 365 * 100), 100);
        const healthColor = healthPct > 70 ? 'var(--success)' : healthPct > 40 ? 'var(--warn)' : 'var(--danger)';
        const rulColor = rulPct > 50 ? 'var(--success)' : rulPct > 20 ? 'var(--warn)' : 'var(--danger)';

        const card = document.createElement('div');
        card.className = 'pump-card' + (i === selectedPump ? ' active' : '');
        card.onclick = () => selectPump(i);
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

function updateDiagnosisPanel() {
    const panel = document.getElementById('diagnosis-panel');
    const diag = pumpData[selectedPump]?.diagnosis;
    if (!diag) {
        panel.innerHTML = '<div class="diagnosis-card"><div class="diag-header"><span style="font-size:12px">等待诊断数据...</span></div></div>';
        return;
    }
    const confPct = Math.round(diag.confidence * 100);
    panel.innerHTML = `
        <div class="diagnosis-card">
            <div class="diag-header">
                <span style="font-size:12px">PUMP-${selectedPump}</span>
                <span class="fault-badge ${diag.fault_type}">${FAULT_LABELS[diag.fault_type] || diag.fault_type}</span>
            </div>
            <div style="font-size:11px;color:var(--text-dim);margin-bottom:4px">
                严重度: <span style="color:${diag.severity === 'critical' || diag.severity === 'severe' ? 'var(--danger)' : diag.severity === 'moderate' ? 'var(--warn)' : 'var(--success)'}">${SEVERITY_LABELS[diag.severity] || diag.severity}</span>
            </div>
            <div style="font-size:11px;color:var(--text-dim)">
                置信度: ${confPct}%
                <div class="confidence-bar"><div class="confidence-fill" style="width:${confPct}%"></div></div>
            </div>
            ${diag.affected_sensors && diag.affected_sensors.length > 0 ?
                `<div style="font-size:10px;color:var(--text-dim);margin-top:4px">影响传感器: ${diag.affected_sensors.slice(0, 8).join(', ')}${diag.affected_sensors.length > 8 ? '...' : ''}</div>` : ''}
            ${diag.details ? `<div style="font-size:10px;color:var(--text-dim);margin-top:4px">${diag.details.substring(0, 120)}</div>` : ''}
        </div>
    `;
}

function updatePredictionPanel() {
    const panel = document.getElementById('prediction-panel');
    const pred = pumpData[selectedPump]?.prediction;
    if (!pred) {
        panel.innerHTML = '<div class="diagnosis-card"><span style="font-size:12px">等待预测数据...</span></div>';
        return;
    }
    const rulColor = pred.rul_days > 90 ? 'var(--success)' : pred.rul_days > 30 ? 'var(--warn)' : 'var(--danger)';
    const hiPct = Math.round(pred.health_index * 100);
    const hiColor = hiPct > 70 ? 'var(--success)' : hiPct > 40 ? 'var(--warn)' : 'var(--danger)';
    panel.innerHTML = `
        <div class="diagnosis-card">
            <div style="font-size:12px;margin-bottom:6px">PUMP-${selectedPump} 退化预测</div>
            <div class="pump-metrics">
                <div class="metric"><span class="metric-label">RUL:</span><span class="metric-value" style="color:${rulColor}">${pred.rul_days.toFixed(1)}天</span></div>
                <div class="metric"><span class="metric-label">健康指数:</span><span class="metric-value" style="color:${hiColor}">${hiPct}%</span></div>
                <div class="metric"><span class="metric-label">温度变化率:</span><span class="metric-value">${pred.temp_change_rate?.toFixed(3) || '-'}</span></div>
                <div class="metric"><span class="metric-label">振动趋势:</span><span class="metric-value">${pred.vibration_trend?.toFixed(3) || '-'}</span></div>
            </div>
            ${pred.rul_days < 30 ? '<div style="color:var(--danger);font-size:11px;margin-top:6px;font-weight:600">⚠ RUL低于30天，已自动生成维修工单</div>' : ''}
        </div>
    `;
}

function updateAlertPanel() {
    const panel = document.getElementById('alert-panel');
    if (alertList.length === 0) {
        panel.innerHTML = '<div style="font-size:12px;color:var(--text-dim)">暂无告警</div>';
        return;
    }
    panel.innerHTML = alertList.slice(0, 20).map(a => `
        <div class="alert-item ${a.alert_level === 2 ? 'level2' : ''}">
            <div class="alert-time">${a.alert_level === 2 ? '二级告警' : '一级告警'} - PUMP-${a.pump_id}</div>
            <div class="alert-msg">${a.message || ''}</div>
            ${a.alert_id ? `<button class="alert-ack-btn" onclick="acknowledgeAlert('${a.alert_id}')">确认</button>` : ''}
        </div>
    `).join('');
}

async function updateMaintenancePanel() {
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
            </div>
        `).join('');
    } catch (e) {
        panel.innerHTML = '<div style="font-size:12px;color:var(--text-dim)">暂无维修工单</div>';
    }
}

async function acknowledgeAlert(alertId) {
    try {
        await fetch(`${API_BASE}/api/alerts/${alertId}/acknowledge`, { method: 'POST' });
        alertList = alertList.filter(a => a.alert_id !== alertId);
        updateAlertPanel();
    } catch (e) {}
}

function showToast(alert) {
    const container = document.getElementById('toast-container');
    const toast = document.createElement('div');
    toast.className = `toast level${alert.alert_level || 1}`;
    toast.innerHTML = `<strong>${alert.alert_level === 2 ? '二级告警' : '一级告警'}</strong><br>PUMP-${alert.pump_id}: ${alert.message || ''}`;
    container.appendChild(toast);
    setTimeout(() => { toast.remove(); }, 5000);
}

async function fetchInitialData() {
    try {
        const resp = await fetch(`${API_BASE}/api/pumps`);
        const pumps = await resp.json();
        pumps.forEach(p => {
            if (pumpData[p.pump_id]) {
                Object.assign(pumpData[p.pump_id], p);
            }
        });
        updateLeftPanel();
    } catch (e) {}

    for (let i = 1; i <= 4; i++) {
        try {
            const resp = await fetch(`${API_BASE}/api/pump/${i}/diagnosis`);
            const diag = await resp.json();
            if (diag && pumpData[i]) pumpData[i].diagnosis = diag;
        } catch (e) {}
        try {
            const resp = await fetch(`${API_BASE}/api/pump/${i}/prediction`);
            const pred = await resp.json();
            if (pred && pumpData[i]) pumpData[i].prediction = pred;
        } catch (e) {}
    }

    try {
        const resp = await fetch(`${API_BASE}/api/alerts`);
        const alerts = await resp.json();
        alertList = alerts || [];
    } catch (e) {}

    updateLeftPanel();
    updateDiagnosisPanel();
    updatePredictionPanel();
    updateAlertPanel();
    updateMaintenancePanel();
}

function updateClock() {
    const now = new Date();
    document.getElementById('clock').textContent = now.toLocaleString('zh-CN');
}

function onWindowResize() {
    const container = document.getElementById('three-container');
    threeCamera.aspect = container.clientWidth / container.clientHeight;
    threeCamera.updateProjectionMatrix();
    threeRenderer.setSize(container.clientWidth, container.clientHeight);
}

function animate() {
    animationId = requestAnimationFrame(animate);
    orbitControls.update();
    updateSensorColors();
    updateHeatmaps();
    threeRenderer.render(threeScene, threeCamera);
}

init();
