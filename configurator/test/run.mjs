// End-to-end check of the configurator: load the fixture VRM, verify auto-classification,
// slot visibility, export package contents. Run: npm run build && npm test
import { chromium } from 'playwright';
import { fileURLToPath } from 'node:url';
import path from 'node:path';
import fs from 'node:fs';
import { unzipSync, strFromU8 } from 'fflate';

const here = path.dirname(fileURLToPath(import.meta.url));
const dist = path.resolve(here, '../dist/index.html');
const fixture = path.resolve(here, '../../tests/fixtures/avatar/avatar.vrm');
const outDir = process.env.OUT_DIR || path.resolve(here, '../test-output');
fs.mkdirSync(outDir, { recursive: true });

let failures = 0;
const check = (cond, msg) => { console.log(`${cond ? 'ok  ' : 'FAIL'} ${msg}`); if (!cond) failures++; };

const browser = await chromium.launch({ args: ['--use-gl=swiftshader', '--enable-unsafe-swiftshader'] });
const page = await browser.newPage({ viewport: { width: 1400, height: 860 }, acceptDownloads: true });
const errors = [];
page.on('pageerror', (e) => errors.push(e.message));
page.on('console', (m) => { if (m.type() === 'error') errors.push(m.text()); });

await page.goto('file://' + dist);
await page.setInputFiles('#file', fixture);
await page.waitForFunction(() => document.body.classList.contains('has-model'), null, { timeout: 30000 });
const status = await page.textContent('#status');
check(/VRM 1\.0/.test(status) && /5 spring joints/.test(status), `status: ${status}`);

const mats = await page.evaluate(() => Object.fromEntries(window.__ervroid.state.profile.materials.map((m) => [m.name.replace(/ \(Instance\).*/, ''), `${m.class}/${m.slot}`])));
console.log(mats);
check(mats['N00_000_00_Body_00_SKIN'] === 'skin/always', 'body is skin, always visible');
check(mats['N00_002_01_Tops_01_CLOTH'] === 'cloth/chest', 'tops bound to chest');
check(mats['N00_003_01_Bottoms_01_CLOTH'] === 'cloth/legs', 'bottoms bound to legs');
check(mats['N00_007_01_Shoes_01_CLOTH'] === 'cloth/legs', 'shoes bound to legs');
check(mats['N00_005_01_Accessory_Glove_01_CLOTH'] === 'cloth/arms', 'gloves bound to arms');
check(mats['N00_010_01_Accessory_Hat_01_CLOTH'] === 'cloth/head', 'hat bound to head');
check(mats['N00_000_Hair_00_HAIR'] === 'hair/always', 'hair always visible');
check(mats['N00_000_00_EyeIris_00_EYE'] === 'eye_iris/always', 'iris detected');

const height = await page.evaluate(() => window.__ervroid.state.profile.height.avatarMeters);
check(Math.abs(height - 1.79) < 0.02, `measured avatar height ${height}`);

const visible = () => page.evaluate(() => Object.fromEntries(window.__ervroid.state.entries.map((e) => [e.name.replace(/ \(Instance\).*/, ''), e.meshes[0].visible])));
await page.waitForTimeout(300);
let v = await visible();
check(v['N00_002_01_Tops_01_CLOTH'] === false && v['N00_000_00_Body_00_SKIN'] === true, 'nothing equipped: tops hidden, body shown');
await page.click('[data-tab=tab-equip]');
await page.check('input[data-slot=chest]');
await page.waitForTimeout(300);
v = await visible();
check(v['N00_002_01_Tops_01_CLOTH'] === true && v['N00_003_01_Bottoms_01_CLOTH'] === false, 'chest equipped: tops shown, bottoms still hidden');
const tint = await page.evaluate(() => {
  const e = window.__ervroid.state.entries.find((x) => x.name.includes('Tops'));
  return { s: e.preview.uniforms.uTintStrength.value, c: e.preview.uniforms.uTint.value.getHexString(), metal: e.meshes[0].material.metalness };
});
check(tint.s > 0.5 && tint.metal === 1, `tops inherit equipped knight armor (metal, tint ${tint.c})`);

await page.click('#equip-all');
await page.fill('#fx-wet', '0.8');
await page.dispatchEvent('#fx-wet', 'input');
await page.click('[data-tab=tab-eyes]');
await page.selectOption('#eyes select', 'dragon');
await page.click('input[value=run]');
await page.waitForTimeout(900);
const iris = await page.evaluate(() => {
  const e = window.__ervroid.state.entries.find((x) => x.name.includes('EyeIris'));
  return e.meshes[0].material.emissiveIntensity;
});
check(iris > 0.5, `dragon eyes glow (emissive ${iris.toFixed(2)})`);
await page.screenshot({ path: path.join(outDir, 'configurator.png') });

const [dl] = await Promise.all([page.waitForEvent('download'), page.click('#export-zip')]);
const zipPath = path.join(outDir, await dl.suggestedFilename());
await dl.saveAs(zipPath);
const files = unzipSync(fs.readFileSync(zipPath));
const names = Object.keys(files);
check(names.some((n) => n.endsWith('/avatar.vrm')) && names.some((n) => n.endsWith('/avatar.json')), `package contains ${names.join(', ')}`);
const profile = JSON.parse(strFromU8(files[names.find((n) => n.endsWith('avatar.json'))]));
check(profile.schema === 'er-vroid/avatar@1' && profile.materials.length === 10, 'profile schema + 10 materials');
fs.writeFileSync(path.join(outDir, 'avatar.avatar.json'), JSON.stringify(profile, null, 2));

// VRM 0.x (most VRoid Studio exports): loads, faces the camera, same auto-classification
await page.setInputFiles('#file', path.resolve(here, '../../tests/fixtures/avatar_vrm0/avatar.vrm'));
await page.waitForFunction(() => /VRM 0\.x/.test(document.querySelector('#status').textContent), null, { timeout: 30000 });
const v0 = await page.evaluate(() => {
  const s = window.__ervroid.state;
  const head = s.vrm.humanoid.getRawBoneNode('leftHand').getWorldPosition(new s.vrm.scene.position.constructor());
  return { mats: s.profile.materials.filter((m) => m.slot !== 'always').length, leftHandX: head.x, springs: s.vrm.springBoneManager.joints.size };
});
check(v0.mats === 5 && v0.springs === 7, `VRM 0.x: ${v0.mats} slot-bound materials, ${v0.springs} spring joints (0.x simulates leaf joints too)`);
check(v0.leftHandX > 0, 'VRM 0.x rotated to face +Z (left hand on +X)');

check(errors.length === 0, `no page errors ${errors.join(' | ')}`);
await browser.close();
console.log(failures ? `${failures} failure(s)` : 'all configurator checks passed');
process.exit(failures ? 1 : 0);
