// Preview of how the avatar will look in game: VRoid textures kept, surface response swapped for
// the chosen Elden Ring material family, equipment tint + status effects (wet/blood/fire) applied.
//
// The tint formula must match the runtime/builder:
//   final = desaturate(tex, s) * mix(1, itemColor, s)
// tools/build_avatar.py bakes desaturate(tex, s) into the texture for inheritEquipment materials and
// the runtime writes mix(1, itemColor, s) into the MATBIN diffuse multiplier.
import * as THREE from 'three';
import { CLASS_PRESETS } from './profile.js';

const TINT_CHUNK = /* glsl */ `
#include <map_fragment>
{
  float l = dot(diffuseColor.rgb, vec3(0.299, 0.587, 0.114));
  diffuseColor.rgb = mix(diffuseColor.rgb, vec3(l), uTintStrength) * mix(vec3(1.0), uTint, uTintStrength);
  // blood: darkens and reddens, stronger on rough/upward surfaces in game; uniform here
  diffuseColor.rgb = mix(diffuseColor.rgb, diffuseColor.rgb * vec3(0.45, 0.04, 0.03), uBlood);
  // wetness darkens albedo (roughness handled on the CPU side)
  diffuseColor.rgb *= mix(1.0, 0.68, uWet * uPorosity);
}
`;

export class PreviewMaterial {
  constructor(source) {
    this.source = source;
    this.map = source.map || source.uniforms?.map?.value || null;
    this.alphaTest = source.alphaTest ?? source.uniforms?.alphaTest?.value ?? 0;
    this.transparent = !!source.transparent;
    this.uniforms = {
      uTint: { value: new THREE.Color(1, 1, 1) },
      uTintStrength: { value: 0 },
      uBlood: { value: 0 },
      uWet: { value: 0 },
      uPorosity: { value: 1 },
    };
    this.pbr = new THREE.MeshPhysicalMaterial({
      name: `${source.name} (ER preview)`,
      map: this.map,
      transparent: this.transparent,
      alphaTest: this.alphaTest,
      side: source.side ?? THREE.FrontSide,
      depthWrite: source.depthWrite ?? true,
    });
    this.pbr.onBeforeCompile = (shader) => {
      Object.assign(shader.uniforms, this.uniforms);
      shader.fragmentShader = shader.fragmentShader
        .replace('void main() {', 'uniform vec3 uTint; uniform float uTintStrength, uBlood, uWet, uPorosity;\nvoid main() {')
        .replace('#include <map_fragment>', TINT_CHUNK);
    };
    this.unlit = new THREE.MeshBasicMaterial({ map: this.map, transparent: this.transparent, alphaTest: this.alphaTest, side: this.pbr.side });
  }

  // state: { cls, tint (THREE.Color|null), tintStrength, wet, blood, fire, time, eyeGlow (Color|null), eyeStrength }
  apply(state) {
    const preset = CLASS_PRESETS[state.cls] || CLASS_PRESETS.cloth;
    if (preset.unlit) return this.unlit;
    const m = this.pbr;
    const wet = state.wet || 0;
    m.metalness = preset.metalness;
    m.roughness = THREE.MathUtils.lerp(preset.roughness, 0.08, wet * 0.85);
    m.sheen = preset.sheen || 0;
    m.sheenRoughness = 0.6;
    m.clearcoat = Math.max(preset.clearcoat || 0, wet * 0.9);
    m.clearcoatRoughness = 0.1;
    this.uniforms.uPorosity.value = preset.metalness > 0.5 ? 0.25 : 1.0;
    this.uniforms.uWet.value = wet;
    this.uniforms.uBlood.value = state.blood || 0;
    if (state.tint) {
      this.uniforms.uTint.value.copy(state.tint);
      this.uniforms.uTintStrength.value = state.tintStrength;
    } else {
      this.uniforms.uTintStrength.value = 0;
    }

    m.emissive.setRGB(0, 0, 0);
    m.emissiveMap = null;
    m.emissiveIntensity = 1;
    if (state.eyeGlow) {
      // iris recolour: tint towards the effect colour and let it glow through the iris texture
      this.uniforms.uTint.value.copy(state.eyeGlow);
      this.uniforms.uTintStrength.value = state.eyeStrength;
      if (state.eyeEmissive) {
        m.emissive.copy(state.eyeGlow);
        m.emissiveMap = this.map;
        m.emissiveIntensity = 2.0 * state.eyeStrength;
      }
    }
    if (state.fire > 0) {
      const flicker = 0.75 + 0.25 * Math.sin(state.time * 23.0) * Math.sin(state.time * 7.3);
      m.emissive.setRGB(1.0, 0.35, 0.05);
      m.emissiveMap = null;
      m.emissiveIntensity = state.fire * flicker * 0.9;
    }
    return m;
  }

  dispose() { this.pbr.dispose(); this.unlit.dispose(); }
}
