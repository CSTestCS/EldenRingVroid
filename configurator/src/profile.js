// Avatar profile model: defaults, VRoid name heuristics, (de)serialisation.
// The schema lives in /schema/avatar-profile.schema.json and is shared with the runtime.

export const SCHEMA_ID = 'er-vroid/avatar@1';

export const SLOTS = ['always', 'head', 'chest', 'arms', 'legs', 'never'];
export const EQUIP_SLOTS = ['head', 'chest', 'arms', 'legs'];

export const MATERIAL_CLASSES = [
  'skin', 'hair', 'cloth', 'leather', 'metal', 'chainmail', 'fur', 'wood', 'glass',
  'eye_iris', 'eye_white', 'eye_highlight', 'face_detail', 'unlit',
];

// PBR approximation of each Elden Ring material family, used only for the preview.
// The real look comes from the game MATBIN chosen by the builder (see runtime/data/material_classes.json).
export const CLASS_PRESETS = {
  skin:          { roughness: 0.55, metalness: 0.0, sheen: 0.25 },
  hair:          { roughness: 0.4,  metalness: 0.0, sheen: 0.6 },
  cloth:         { roughness: 0.9,  metalness: 0.0, sheen: 0.8 },
  leather:       { roughness: 0.6,  metalness: 0.0, sheen: 0.2, clearcoat: 0.25 },
  metal:         { roughness: 0.3,  metalness: 1.0 },
  chainmail:     { roughness: 0.45, metalness: 0.9 },
  fur:           { roughness: 1.0,  metalness: 0.0, sheen: 1.0 },
  wood:          { roughness: 0.75, metalness: 0.0 },
  glass:         { roughness: 0.05, metalness: 0.0, clearcoat: 1.0 },
  eye_iris:      { roughness: 0.15, metalness: 0.0, clearcoat: 1.0 },
  eye_white:     { roughness: 0.2,  metalness: 0.0, clearcoat: 1.0 },
  eye_highlight: { roughness: 0.2,  metalness: 0.0, unlit: true },
  face_detail:   { roughness: 0.8,  metalness: 0.0 },
  unlit:         { roughness: 1.0,  metalness: 0.0, unlit: true },
};

// Equipment "looks" offered in the preview so the user can see inheritance in action.
// In game these come from the equipped item (tools/gen_equipment_palette.py).
export const PREVIEW_ITEMS = {
  head:  [{ label: 'Iron helm',      class: 'metal',     color: '#8a8f96' }, { label: 'Cloth hood', class: 'cloth', color: '#5b4a3a' }],
  chest: [{ label: 'Knight armor',   class: 'metal',     color: '#b59a5a' }, { label: 'Blue robe',  class: 'cloth', color: '#2f4f8f' }, { label: 'Leather vest', class: 'leather', color: '#6b4226' }],
  arms:  [{ label: 'Chain gauntlets', class: 'chainmail', color: '#7d8088' }, { label: 'Leather gloves', class: 'leather', color: '#3e2a1c' }],
  legs:  [{ label: 'Greaves',        class: 'metal',     color: '#6f737a' }, { label: 'Wool trousers', class: 'cloth', color: '#4a4f3a' }],
};

export function baseMaterialName(name) {
  return (name || '').replace(/ \(Outline\)$/, '');
}

// VRoid Studio material names look like "N00_002_01_Tops_01_CLOTH (Instance)".
// Guess class + slot from them; everything is editable afterwards.
export function guessMaterial(name) {
  const n = name.toLowerCase();
  const has = (...k) => k.some((s) => n.includes(s));
  let cls = 'cloth';
  let slot = 'always';
  const hideWhen = [];

  if (has('eyeiris', 'eye_iris', 'iris')) cls = 'eye_iris';
  else if (has('eyewhite', 'eye_white', 'sclera')) cls = 'eye_white';
  else if (has('eyehighlight', 'highlight')) cls = 'eye_highlight';
  else if (has('facebrow', 'faceeyeline', 'faceeyelash', 'eyeline', 'eyelash', 'brow', 'facemouth', 'mouth')) cls = 'face_detail';
  else if (has('hairback', '_hair', 'hair')) { cls = 'hair'; }
  else if (has('skin', 'face_00', '_face', 'body_00')) cls = 'skin';
  else if (has('metal', 'armor', 'armour', 'plate')) cls = 'metal';
  else if (has('leather', 'belt', 'boots')) cls = 'leather';
  else if (has('fur')) cls = 'fur';
  else if (has('glass', 'lens')) cls = 'glass';

  if (has('tops', 'shirt', 'jacket', 'coat', 'onepiece', 'dress')) slot = 'chest';
  else if (has('bottoms', 'pants', 'skirt', 'shorts', 'shoes', 'boots', 'socks')) slot = 'legs';
  else if (has('glove', 'gauntlet', 'sleeve')) slot = 'arms';
  else if (has('hat', 'helmet', 'cap', 'hood', 'accessory_head', 'hairaccessory')) slot = 'head';

  return { class: cls, slot, hideWhen, inheritEquipment: slot !== 'always', tintStrength: 0.65 };
}

export function newProfile({ name, modelFile, vrmVersion, avatarMeters, materialNames }) {
  return {
    schema: SCHEMA_ID,
    name,
    model: modelFile,
    vrmVersion,
    height: { avatarMeters: round(avatarMeters, 3), mode: 'matchPlayer', manualMeters: round(avatarMeters, 3) },
    materials: materialNames.map((m) => ({ name: m, ...guessMaterial(m) })),
    eyes: { recolor: true, glow: true, strength: 0.85 },
    springBones: { enabled: true, stiffnessScale: 1, gravityScale: 1, dragScale: 1 },
    ik: { hands: true, feet: true },
  };
}

// Merge a previously saved profile onto the materials found in the loaded model.
export function mergeProfile(base, saved) {
  const byName = new Map((saved.materials || []).map((m) => [m.name, m]));
  return {
    ...base,
    ...pick(saved, ['name', 'eyes', 'springBones', 'ik']),
    height: { ...base.height, ...(saved.height || {}), avatarMeters: base.height.avatarMeters },
    materials: base.materials.map((m) => (byName.has(m.name) ? { ...m, ...byName.get(m.name), name: m.name } : m)),
  };
}

export function validateProfile(p) {
  const errors = [];
  if (p.schema !== SCHEMA_ID) errors.push(`schema must be ${SCHEMA_ID}`);
  if (!p.name) errors.push('name is required');
  if (!p.model) errors.push('model is required');
  for (const m of p.materials || []) {
    if (!MATERIAL_CLASSES.includes(m.class)) errors.push(`${m.name}: unknown class ${m.class}`);
    if (!SLOTS.includes(m.slot)) errors.push(`${m.name}: unknown slot ${m.slot}`);
    for (const h of m.hideWhen || []) if (!EQUIP_SLOTS.includes(h)) errors.push(`${m.name}: bad hideWhen ${h}`);
    if (m.tintStrength < 0 || m.tintStrength > 1) errors.push(`${m.name}: tintStrength out of range`);
  }
  if (!(p.materials || []).some((m) => m.class === 'eye_iris')) errors.push('warning: no material is marked eye_iris, eye effects will be skipped');
  return errors;
}

// Same rule the runtime uses (runtime/core/src/appearance.cpp: isMaterialVisible).
export function isVisible(mat, equipped) {
  if (mat.slot === 'never') return false;
  if (mat.slot !== 'always' && !equipped[mat.slot]) return false;
  return !(mat.hideWhen || []).some((s) => equipped[s]);
}

function pick(o, keys) {
  const r = {};
  for (const k of keys) if (o[k] !== undefined) r[k] = o[k];
  return r;
}
function round(v, d) { const f = 10 ** d; return Math.round(v * f) / f; }
