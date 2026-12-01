import * as THREE from 'three';
import { GLTFLoader } from 'three/examples/jsm/loaders/GLTFLoader.js';
import { OrbitControls } from 'three/examples/jsm/controls/OrbitControls.js';
import { RoomEnvironment } from 'three/examples/jsm/environments/RoomEnvironment.js';
import { VRMLoaderPlugin, VRMUtils } from '@pixiv/three-vrm';
import { zipSync, strToU8 } from 'fflate';
import boneMap from '../../runtime/data/er_c0000_humanoid.json';
import {
  SLOTS, EQUIP_SLOTS, MATERIAL_CLASSES, PREVIEW_ITEMS,
  baseMaterialName, newProfile, mergeProfile, validateProfile, isVisible,
} from './profile.js';
import { PreviewMaterial } from './preview-materials.js';

// Height of a default Tarnished, used only until the runtime measures the real player.
const REFERENCE_PLAYER_HEIGHT = 1.75;

const EYE_EFFECTS = {
  none:    null,
  dragon:  { label: 'Dragon eyes (Dragon Communion)', color: '#ff7a1a', glow: true },
  frenzy:  { label: 'Frenzied Flame', color: '#ffd21a', glow: true },
  blood:   { label: 'Bloodlord / Mohg', color: '#c0101a', glow: true },
  custom:  { label: 'Custom', color: '#66ccff', glow: true },
};

const state = {
  vrm: null,
  vrmBytes: null,
  vrmFileName: 'avatar.vrm',
  profile: null,
  entries: [],          // { name, meshes: [Mesh], original: Material[], preview: PreviewMaterial }
  viewMode: 'game',     // 'game' | 'vroid'
  equipped: { head: false, chest: false, arms: false, legs: false },
  items: { head: 0, chest: 0, arms: 0, legs: 0 },
  effects: { wet: 0, blood: 0, fire: 0 },
  eyeEffect: 'none',
  customEyeColor: '#66ccff',
  anim: 'idle',
  selected: null,
  showGameScale: true,
};

// ---------------------------------------------------------------- scene
const canvas = document.getElementById('viewport');
const renderer = new THREE.WebGLRenderer({ canvas, antialias: true, preserveDrawingBuffer: true });
renderer.setPixelRatio(Math.min(devicePixelRatio, 2));
renderer.outputColorSpace = THREE.SRGBColorSpace;
renderer.toneMapping = THREE.ACESFilmicToneMapping;
const scene = new THREE.Scene();
scene.background = new THREE.Color(0x14161a);
const camera = new THREE.PerspectiveCamera(30, 1, 0.05, 50);
camera.position.set(0, 1.3, 3.6);
const controls = new OrbitControls(camera, canvas);
controls.target.set(0, 0.95, 0);
controls.update();

// metals need something to reflect, otherwise they render black
scene.environment = new THREE.PMREMGenerator(renderer).fromScene(new RoomEnvironment(), 0.04).texture;
scene.environmentIntensity = 0.6;
scene.add(new THREE.HemisphereLight(0xcfd8ff, 0x3a2f24, 0.8));
const sun = new THREE.DirectionalLight(0xfff1d6, 2.2);
sun.position.set(1.5, 3, 2);
scene.add(sun);
const rim = new THREE.DirectionalLight(0x9fb4ff, 1.0);
rim.position.set(-2, 2, -2);
scene.add(rim);

const grid = new THREE.GridHelper(4, 16, 0x3a3f48, 0x262a31);
scene.add(grid);

// silhouette of the default player height, so the user sees the scale match
const heightMarker = new THREE.Group();
{
  const mat = new THREE.LineDashedMaterial({ color: 0xd4af37, dashSize: 0.04, gapSize: 0.03 });
  const g = new THREE.BufferGeometry().setFromPoints([new THREE.Vector3(-0.45, 1, 0), new THREE.Vector3(0.45, 1, 0)]);
  const line = new THREE.Line(g, mat);
  line.computeLineDistances();
  heightMarker.add(line);
  heightMarker.position.z = 0;
  scene.add(heightMarker);
}

const avatarRoot = new THREE.Group();
scene.add(avatarRoot);

function resize() {
  const r = canvas.parentElement.getBoundingClientRect();
  renderer.setSize(r.width, r.height, false);
  camera.aspect = r.width / Math.max(1, r.height);
  camera.updateProjectionMatrix();
}
new ResizeObserver(resize).observe(canvas.parentElement);

// ---------------------------------------------------------------- loading
const loader = new GLTFLoader();
loader.register((parser) => new VRMLoaderPlugin(parser));

async function loadVRM(bytes, fileName, savedProfile) {
  setStatus(`Loading ${fileName}…`);
  const gltf = await loader.parseAsync(bytes.buffer.slice(bytes.byteOffset, bytes.byteOffset + bytes.byteLength), '');
  const vrm = gltf.userData.vrm;
  if (!vrm) throw new Error('This file is not a VRM (no VRM extension found).');

  if (state.vrm) {
    avatarRoot.remove(state.vrm.scene);
    VRMUtils.deepDispose(state.vrm.scene);
    state.entries.forEach((e) => e.preview.dispose());
  }
  const isVrm0 = vrm.meta?.metaVersion === '0';
  if (isVrm0) VRMUtils.rotateVRM0(vrm);
  VRMUtils.removeUnnecessaryVertices(gltf.scene);
  vrm.scene.traverse((o) => { o.frustumCulled = false; });

  state.vrm = vrm;
  state.restHipsY = undefined;
  state.vrmBytes = bytes;
  state.vrmFileName = fileName;
  avatarRoot.add(vrm.scene);

  // group meshes by material
  const byName = new Map();
  vrm.scene.traverse((o) => {
    if (!o.isMesh) return;
    const mats = Array.isArray(o.material) ? o.material : [o.material];
    const base = mats.find((m) => !m.name.endsWith(' (Outline)')) || mats[0];
    const name = baseMaterialName(base.name) || `material_${byName.size}`;
    if (!byName.has(name)) byName.set(name, { name, meshes: [], original: [], preview: new PreviewMaterial(base) });
    const e = byName.get(name);
    e.meshes.push(o);
    e.original.push(o.material);
  });
  state.entries = [...byName.values()];

  vrm.scene.updateMatrixWorld(true);
  const avatarMeters = measureHeight(vrm);
  let profile = newProfile({
    name: fileName.replace(/\.vrm$/i, ''),
    modelFile: 'avatar.vrm',
    vrmVersion: isVrm0 ? '0.x' : '1.0',
    avatarMeters,
    materialNames: state.entries.map((e) => e.name),
  });
  if (savedProfile) profile = mergeProfile(profile, savedProfile);
  state.profile = profile;
  state.selected = null;

  renderAll();
  setStatus(`Loaded ${fileName} (VRM ${profile.vrmVersion}, ${state.entries.length} materials, ${countSpringJoints(vrm)} spring joints)`);
  document.body.classList.add('has-model');
}

function measureHeight(vrm) {
  // feet to top of head in rest pose; the head bone alone underestimates (hair/skull), so use the
  // vertical extent of all skinned geometry that is not marked as an always-hidden accessory.
  const box = new THREE.Box3().setFromObject(vrm.scene, true);
  return Math.max(0.1, box.max.y - Math.min(0, box.min.y));
}

function countSpringJoints(vrm) {
  const sbm = vrm.springBoneManager;
  return sbm ? sbm.joints.size : 0;
}

// ---------------------------------------------------------------- per-frame appearance
function itemFor(slot) {
  return PREVIEW_ITEMS[slot][state.items[slot]];
}

function eyeEffect() {
  const fx = EYE_EFFECTS[state.eyeEffect];
  if (!fx) return null;
  return { ...fx, color: state.eyeEffect === 'custom' ? state.customEyeColor : fx.color };
}

function updateAppearance(time) {
  const p = state.profile;
  if (!p) return;
  const fx = eyeEffect();
  for (const e of state.entries) {
    const m = p.materials.find((x) => x.name === e.name);
    const visible = isVisible(m, state.equipped);
    const highlight = state.selected === e.name;
    for (let i = 0; i < e.meshes.length; i++) {
      const mesh = e.meshes[i];
      mesh.visible = visible || (highlight && m.slot !== 'never');
      if (state.viewMode === 'vroid') {
        mesh.material = e.original[i];
        continue;
      }
      let cls = m.class;
      let tint = null;
      if (m.slot !== 'always' && m.slot !== 'never' && m.inheritEquipment && state.equipped[m.slot]) {
        const item = itemFor(m.slot);
        cls = item.class;
        tint = new THREE.Color(item.color);
      }
      const isIris = m.class === 'eye_iris';
      const mat = e.preview.apply({
        cls,
        tint,
        tintStrength: m.tintStrength ?? 0.65,
        wet: state.effects.wet,
        blood: m.class.startsWith('eye') ? 0 : state.effects.blood,
        fire: m.class.startsWith('eye') ? 0 : state.effects.fire,
        time,
        eyeGlow: isIris && fx && p.eyes.recolor ? new THREE.Color(fx.color) : null,
        eyeEmissive: isIris && fx && p.eyes.glow,
        eyeStrength: p.eyes.strength,
      });
      // keep the outline pass from the VRM out of the game preview (the game has no outlines)
      mesh.material = mat;
      if (highlight) {
        mat.emissive.setRGB(0.25, 0.18, 0.0);
        mat.emissiveIntensity = 0.6 + 0.4 * Math.sin(time * 6);
      }
    }
  }

  // uniform scale to the player height: never per-bone, so proportions are untouched
  const target = p.height.mode === 'manual' ? p.height.manualMeters : REFERENCE_PLAYER_HEIGHT;
  const s = state.showGameScale ? target / p.height.avatarMeters : 1;
  avatarRoot.scale.setScalar(s);
  heightMarker.position.y = target - 1;
  heightMarker.visible = state.showGameScale;
}

// ---------------------------------------------------------------- procedural preview motion
// Drives the normalized humanoid with rotations only (same contract as the runtime retargeter),
// so spring bones and proportions can be judged in motion.
const q = new THREE.Quaternion();
const e3 = new THREE.Euler();
function pose(name, x, y, z) {
  const node = state.vrm.humanoid.getNormalizedBoneNode(name);
  if (!node) return;
  node.quaternion.copy(q.setFromEuler(e3.set(x, y, z)));
}
function animate(t) {
  const h = state.vrm.humanoid;
  h.resetNormalizedPose();
  const hips = h.getNormalizedBoneNode('hips');
  const restHips = state.restHipsY ??= hips.position.y;
  const a = state.anim;
  if (a === 'tpose') return;
  // A-pose arms for everything except T-pose
  pose('leftUpperArm', 0, 0, -1.2);
  pose('rightUpperArm', 0, 0, 1.2);
  if (a === 'idle') {
    const b = Math.sin(t * 1.6);
    pose('spine', 0.03 * b, 0, 0);
    pose('chest', 0.02 * b, 0, 0);
    pose('head', -0.03 * b, 0.15 * Math.sin(t * 0.4), 0);
    pose('leftLowerArm', 0, -0.25, 0);
    pose('rightLowerArm', 0, 0.25, 0);
    hips.position.y = restHips - 0.005 * (1 + b);
  } else if (a === 'run') {
    const w = t * 9;
    const s = Math.sin(w);
    pose('leftUpperLeg', -0.9 * s, 0, 0);
    pose('rightUpperLeg', 0.9 * s, 0, 0);
    pose('leftLowerLeg', 0.9 * Math.max(0, Math.sin(w + 1.4)) + 0.1, 0, 0);
    pose('rightLowerLeg', 0.9 * Math.max(0, -Math.sin(w + 1.4)) + 0.1, 0, 0);
    pose('leftUpperArm', 0.8 * s, 0, -1.25);
    pose('rightUpperArm', -0.8 * s, 0, 1.25);
    pose('leftLowerArm', 0, -1.2, 0);
    pose('rightLowerArm', 0, 1.2, 0);
    pose('spine', 0.25, 0.15 * s, 0);
    hips.position.y = restHips - 0.03 + 0.04 * Math.abs(Math.cos(w));
  } else if (a === 'roll') {
    const k = (t % 1.4) / 1.4;
    const tuck = Math.sin(Math.PI * k);
    pose('spine', 1.2 * tuck, 0, 0);
    pose('chest', 0.6 * tuck, 0, 0);
    pose('leftUpperLeg', -1.6 * tuck, 0, 0);
    pose('rightUpperLeg', -1.6 * tuck, 0, 0);
    pose('leftLowerLeg', 2.2 * tuck, 0, 0);
    pose('rightLowerLeg', 2.2 * tuck, 0, 0);
    hips.position.y = restHips * (1 - 0.55 * tuck);
    hips.quaternion.setFromEuler(e3.set(Math.PI * 2 * k, 0, 0));
  }
}

// ---------------------------------------------------------------- UI
const $ = (sel) => document.querySelector(sel);
const el = (tag, attrs = {}, ...kids) => {
  const n = document.createElement(tag);
  for (const [k, v] of Object.entries(attrs)) {
    if (k.startsWith('on')) n.addEventListener(k.slice(2), v);
    else if (k === 'class') n.className = v;
    else if (v === true) n.setAttribute(k, '');
    else if (v !== false && v != null) n.setAttribute(k, v);
  }
  for (const c of kids.flat()) if (c != null) n.append(c.nodeType ? c : document.createTextNode(c));
  return n;
};
const fill = (node, ...kids) => node.replaceChildren(...kids.flat().filter((k) => k != null));
const select = (options, value, onchange, labels = {}) =>
  el('select', { onchange: (ev) => onchange(ev.target.value) },
    options.map((o) => el('option', { value: o, selected: o === value }, labels[o] || o)));

function setStatus(msg, kind = '') {
  const s = $('#status');
  s.textContent = msg;
  s.dataset.kind = kind;
}

const SLOT_LABELS = { always: 'Always visible', head: 'Head slot', chest: 'Chest slot', arms: 'Arms slot', legs: 'Legs slot', never: 'Never (hidden)' };
const CLASS_LABELS = { eye_iris: 'eye: iris', eye_white: 'eye: white', eye_highlight: 'eye: highlight', face_detail: 'face detail (brows, lashes, mouth)' };

function renderMaterials() {
  const p = state.profile;
  const list = $('#material-list');
  list.replaceChildren();
  const filter = ($('#mat-filter').value || '').toLowerCase();
  for (const m of p.materials) {
    if (filter && !m.name.toLowerCase().includes(filter)) continue;
    const bound = m.slot !== 'always' && m.slot !== 'never';
    const row = el('div', { class: `mat ${state.selected === m.name ? 'selected' : ''}`, 'data-name': m.name },
      el('button', { class: 'mat-name', title: 'Highlight in preview', onclick: () => { state.selected = state.selected === m.name ? null : m.name; renderMaterials(); } }, shortName(m.name)),
      el('label', {}, 'Material', select(MATERIAL_CLASSES, m.class, (v) => { m.class = v; renderMaterials(); }, CLASS_LABELS)),
      el('label', {}, 'Shown', select(SLOTS, m.slot, (v) => { m.slot = v; if (v !== 'always' && v !== 'never' && m.inheritEquipment === undefined) m.inheritEquipment = true; renderMaterials(); }, SLOT_LABELS)),
      el('div', { class: 'hide-when' }, el('span', {}, 'Hide when equipped:'),
        EQUIP_SLOTS.filter((s) => s !== m.slot).map((s) => el('label', { class: 'chk' },
          el('input', { type: 'checkbox', checked: (m.hideWhen || []).includes(s), onchange: (ev) => {
            const set = new Set(m.hideWhen || []);
            ev.target.checked ? set.add(s) : set.delete(s);
            m.hideWhen = [...set];
          } }), s))),
      bound ? el('div', { class: 'inherit' },
        el('label', { class: 'chk' }, el('input', { type: 'checkbox', checked: m.inheritEquipment !== false, onchange: (ev) => { m.inheritEquipment = ev.target.checked; renderMaterials(); } }), 'Inherit material + color from equipped item'),
        m.inheritEquipment !== false ? el('label', {}, 'Tint strength',
          el('input', { type: 'range', min: 0, max: 1, step: 0.05, value: m.tintStrength ?? 0.65, oninput: (ev) => { m.tintStrength = +ev.target.value; } })) : null,
      ) : null,
    );
    list.append(row);
  }
  renderSummary();
}

function shortName(n) {
  return n.replace(/ \(Instance\)$/, '').replace(/^N\d+_\d+_\d+_/, '');
}

function renderSummary() {
  const p = state.profile;
  const counts = Object.fromEntries(SLOTS.map((s) => [s, 0]));
  p.materials.forEach((m) => counts[m.slot]++);
  $('#slot-summary').replaceChildren(...SLOTS.map((s) => el('span', { class: `pill slot-${s}` }, `${SLOT_LABELS[s]}: ${counts[s]}`)));
}

function renderEquipment() {
  const box = $('#equip');
  box.replaceChildren(...EQUIP_SLOTS.map((s) => el('div', { class: 'equip-row' },
    el('label', { class: 'chk' }, el('input', { type: 'checkbox', 'data-slot': s, checked: state.equipped[s], onchange: (ev) => { state.equipped[s] = ev.target.checked; } }), s),
    select(PREVIEW_ITEMS[s].map((_, i) => String(i)), String(state.items[s]), (v) => { state.items[s] = +v; renderEquipment(); },
      Object.fromEntries(PREVIEW_ITEMS[s].map((it, i) => [String(i), `${it.label} (${it.class})`]))),
    el('span', { class: 'swatch', style: `background:${itemFor(s).color}` }),
  )));
}

function renderEyes() {
  const p = state.profile;
  fill($('#eyes'),
    el('label', {}, 'Preview effect', select(Object.keys(EYE_EFFECTS), state.eyeEffect, (v) => { state.eyeEffect = v; renderEyes(); },
      Object.fromEntries(Object.entries(EYE_EFFECTS).map(([k, v]) => [k, v ? v.label : 'None'])))),
    state.eyeEffect === 'custom' ? el('label', {}, 'Color', el('input', { type: 'color', value: state.customEyeColor, oninput: (ev) => { state.customEyeColor = ev.target.value; } })) : null,
    el('label', { class: 'chk' }, el('input', { type: 'checkbox', checked: p.eyes.recolor, onchange: (ev) => { p.eyes.recolor = ev.target.checked; } }), 'Recolor iris'),
    el('label', { class: 'chk' }, el('input', { type: 'checkbox', checked: p.eyes.glow, onchange: (ev) => { p.eyes.glow = ev.target.checked; } }), 'Glow'),
    el('label', {}, 'Strength', el('input', { type: 'range', min: 0, max: 1, step: 0.05, value: p.eyes.strength, oninput: (ev) => { p.eyes.strength = +ev.target.value; } })),
    p.materials.some((m) => m.class === 'eye_iris') ? null : el('p', { class: 'warn' }, 'No material is set to "eye: iris" yet, so eye effects have nothing to recolor.'),
  );
}

function renderBody() {
  const p = state.profile;
  const vrm = state.vrm;
  const missing = boneMap.required.filter((b) => !vrm.humanoid.getRawBoneNode(b));
  const mapped = Object.keys(boneMap.map).filter((b) => vrm.humanoid.getRawBoneNode(b));
  fill($('#body'),
    el('p', {}, `Avatar height: ${p.height.avatarMeters.toFixed(3)} m`),
    el('label', {}, 'Height', select(['matchPlayer', 'manual'], p.height.mode, (v) => { p.height.mode = v; renderBody(); }, { matchPlayer: 'Match the player character (measured in game)', manual: 'Fixed height' })),
    p.height.mode === 'manual' ? el('label', {}, 'Meters', el('input', { type: 'number', min: 0.5, max: 3, step: 0.01, value: p.height.manualMeters, oninput: (ev) => { p.height.manualMeters = +ev.target.value || p.height.avatarMeters; } })) : null,
    el('p', { class: 'hint' }, 'Scaling is uniform (one factor for the whole avatar). Bones are never stretched; animations are applied as rotations, hips get root motion, and IK moves hands and feet onto the game skeleton\'s targets.'),
    el('label', { class: 'chk' }, el('input', { type: 'checkbox', checked: state.showGameScale, onchange: (ev) => { state.showGameScale = ev.target.checked; } }), 'Preview at game scale (gold line = target height)'),
    el('h4', {}, 'Skeleton'),
    el('p', {}, `${mapped.length} of ${Object.keys(boneMap.map).length} Elden Ring bones mapped from VRM humanoid bones.`),
    missing.length ? el('p', { class: 'warn' }, `Missing required bones: ${missing.join(', ')}`) : el('p', { class: 'ok' }, 'All required humanoid bones present.'),
    el('h4', {}, 'IK'),
    el('label', { class: 'chk' }, el('input', { type: 'checkbox', checked: p.ik.hands, onchange: (ev) => { p.ik.hands = ev.target.checked; } }), 'Hands follow the game\'s hand positions (weapon grips)'),
    el('label', { class: 'chk' }, el('input', { type: 'checkbox', checked: p.ik.feet, onchange: (ev) => { p.ik.feet = ev.target.checked; } }), 'Feet follow the game\'s foot positions (no sliding)'),
    el('h4', {}, `Spring bones (${countSpringJoints(vrm)} joints)`),
    el('label', { class: 'chk' }, el('input', { type: 'checkbox', checked: p.springBones.enabled, onchange: (ev) => { p.springBones.enabled = ev.target.checked; } }), 'Simulate spring bones'),
    ...['stiffnessScale', 'gravityScale', 'dragScale'].map((k) => el('label', {}, k.replace('Scale', ' ×'),
      el('input', { type: 'range', min: 0, max: 2, step: 0.05, value: p.springBones[k], oninput: (ev) => { p.springBones[k] = +ev.target.value; applySpringScales(); } }))),
  );
}

let springBase = null;
function applySpringScales() {
  const sbm = state.vrm?.springBoneManager;
  if (!sbm) return;
  const p = state.profile.springBones;
  if (!springBase) springBase = new Map();
  for (const j of sbm.joints) {
    if (!springBase.has(j)) springBase.set(j, { ...j.settings });
    const b = springBase.get(j);
    j.settings.stiffness = b.stiffness * p.stiffnessScale;
    j.settings.gravityPower = b.gravityPower * p.gravityScale;
    j.settings.dragForce = Math.min(1, b.dragForce * p.dragScale);
  }
}

function renderAll() {
  springBase = null;
  $('#avatar-name').value = state.profile.name;
  renderMaterials();
  renderEquipment();
  renderEyes();
  renderBody();
  applySpringScales();
}

// ---------------------------------------------------------------- export
function download(name, data, type) {
  const url = URL.createObjectURL(new Blob([data], { type }));
  const a = el('a', { href: url, download: name });
  document.body.append(a);
  a.click();
  a.remove();
  setTimeout(() => URL.revokeObjectURL(url), 2000);
}

function safeName(n) { return n.replace(/[^A-Za-z0-9_-]+/g, '_').replace(/^_+|_+$/g, '') || 'avatar'; }

function exportProfile() {
  const p = state.profile;
  const issues = validateProfile(p).filter((x) => !x.startsWith('warning'));
  if (issues.length) { setStatus(issues.join('; '), 'error'); return; }
  download(`${safeName(p.name)}.avatar.json`, JSON.stringify(p, null, 2), 'application/json');
}

function exportPackage() {
  const p = state.profile;
  const all = validateProfile(p);
  const errors = all.filter((x) => !x.startsWith('warning'));
  if (errors.length) { setStatus(errors.join('; '), 'error'); return; }
  const dir = `avatars/${safeName(p.name)}`;
  const zip = zipSync({
    [`${dir}/avatar.json`]: strToU8(JSON.stringify(p, null, 2)),
    [`${dir}/avatar.vrm`]: state.vrmBytes,
    [`${dir}/thumbnail.png`]: dataUrlToBytes(snapshot()),
  });
  download(`${safeName(p.name)}.ervroid.zip`, zip, 'application/zip');
  setStatus(`Exported ${dir}. Drop the zip on install/Install-Avatar.bat (or unzip into the mod folder).${all.length ? ' ' + all.join('; ') : ''}`);
}

function snapshot() {
  renderer.render(scene, camera);
  return canvas.toDataURL('image/png');
}
function dataUrlToBytes(u) {
  const b = atob(u.split(',')[1]);
  const a = new Uint8Array(b.length);
  for (let i = 0; i < b.length; i++) a[i] = b.charCodeAt(i);
  return a;
}

// ---------------------------------------------------------------- wiring
async function openFiles(files) {
  const list = [...files];
  const vrmFile = list.find((f) => /\.(vrm|glb)$/i.test(f.name));
  const jsonFile = list.find((f) => /\.json$/i.test(f.name));
  try {
    const saved = jsonFile ? JSON.parse(await jsonFile.text()) : null;
    if (vrmFile) {
      await loadVRM(new Uint8Array(await vrmFile.arrayBuffer()), vrmFile.name, saved);
    } else if (saved && state.vrm) {
      state.profile = mergeProfile(state.profile, saved);
      renderAll();
      setStatus(`Applied ${jsonFile.name}`);
    } else {
      setStatus('Choose a .vrm file (optionally together with a saved .avatar.json).', 'error');
    }
  } catch (err) {
    console.error(err);
    setStatus(err.message || String(err), 'error');
  }
}

$('#file').addEventListener('change', (ev) => openFiles(ev.target.files));
document.addEventListener('dragover', (ev) => { ev.preventDefault(); document.body.classList.add('dragging'); });
document.addEventListener('dragleave', () => document.body.classList.remove('dragging'));
document.addEventListener('drop', (ev) => { ev.preventDefault(); document.body.classList.remove('dragging'); openFiles(ev.dataTransfer.files); });
$('#avatar-name').addEventListener('input', (ev) => { if (state.profile) state.profile.name = ev.target.value; });
$('#mat-filter').addEventListener('input', () => state.profile && renderMaterials());
$('#export-json').addEventListener('click', exportProfile);
$('#export-zip').addEventListener('click', exportPackage);
document.querySelectorAll('[name=view]').forEach((r) => r.addEventListener('change', (ev) => { state.viewMode = ev.target.value; }));
document.querySelectorAll('[name=anim]').forEach((r) => r.addEventListener('change', (ev) => { state.anim = ev.target.value; }));
for (const k of ['wet', 'blood', 'fire']) {
  $(`#fx-${k}`).addEventListener('input', (ev) => { state.effects[k] = +ev.target.value; });
}
$('#equip-all').addEventListener('click', () => { EQUIP_SLOTS.forEach((s) => { state.equipped[s] = true; }); renderEquipment(); });
$('#equip-none').addEventListener('click', () => { EQUIP_SLOTS.forEach((s) => { state.equipped[s] = false; }); renderEquipment(); });
document.querySelectorAll('.tabs button').forEach((b) => b.addEventListener('click', () => {
  document.querySelectorAll('.tabs button').forEach((x) => x.classList.toggle('active', x === b));
  document.querySelectorAll('.tab').forEach((t) => t.hidden = t.id !== b.dataset.tab);
}));

// test hook for automated checks (tools/test_configurator.mjs)
window.__ervroid = { state, loadVRM, validateProfile, isVisible };

const clock = new THREE.Clock();
renderer.setAnimationLoop(() => {
  const dt = Math.min(clock.getDelta(), 1 / 20);
  const t = clock.elapsedTime;
  if (state.vrm) {
    animate(t);
    updateAppearance(t);
    if (state.profile.springBones.enabled) state.vrm.update(dt);
    else { state.vrm.humanoid.update(); state.vrm.expressionManager?.update(); }
  }
  renderer.render(scene, camera);
});
resize();
