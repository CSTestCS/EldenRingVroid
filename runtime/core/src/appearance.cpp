#include "ervroid/appearance.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace ervroid {

bool parseSlot(const std::string& s, Slot& out) {
    static const std::pair<const char*, Slot> table[] = {
        {"always", Slot::Always}, {"head", Slot::Head}, {"chest", Slot::Chest},
        {"arms", Slot::Arms}, {"legs", Slot::Legs}, {"never", Slot::Never}};
    for (auto& [name, slot] : table)
        if (s == name) { out = slot; return true; }
    return false;
}

static float srgbToLinear(float c) { return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); }

Vec3 parseColor(const std::string& hex, const Vec3& fallback) {
    if (hex.size() != 7 || hex[0] != '#') return fallback;
    char* end = nullptr;
    unsigned long v = std::strtoul(hex.c_str() + 1, &end, 16);
    if (!end || *end) return fallback;
    return {srgbToLinear(((v >> 16) & 255) / 255.0f), srgbToLinear(((v >> 8) & 255) / 255.0f), srgbToLinear((v & 255) / 255.0f)};
}

static Vec3 parseColorJson(const Json& j, const Vec3& fallback) {
    if (j.isString()) return parseColor(j.str(), fallback);
    if (j.isArray() && j.size() == 3) return {j[0].f(), j[1].f(), j[2].f()};
    return fallback;
}

bool AvatarProfile::parse(const Json& j, AvatarProfile& out, std::string* err) {
    auto fail = [&](const std::string& m) { if (err) *err = m; return false; };
    if (j["schema"].str() != "er-vroid/avatar@1") return fail("profile: unsupported schema '" + j["schema"].str() + "'");
    out = AvatarProfile{};
    out.name = j["name"].str();
    out.model = j["model"].str("avatar.vrm");
    const Json& h = j["height"];
    out.avatarMeters = h["avatarMeters"].f(1.6f);
    out.heightMatchPlayer = h["mode"].str("matchPlayer") != "manual";
    out.manualMeters = h["manualMeters"].f(out.avatarMeters);
    if (out.avatarMeters <= 0 || out.manualMeters <= 0) return fail("profile: height must be positive");
    for (const Json& m : j["materials"].items()) {
        MaterialRule r;
        r.name = m["name"].str();
        r.cls = m["class"].str("cloth");
        if (!parseSlot(m["slot"].str("always"), r.slot)) return fail("profile: material '" + r.name + "' has unknown slot");
        for (const Json& hw : m["hideWhen"].items()) {
            Slot s;
            if (!parseSlot(hw.str(), s) || s == Slot::Always || s == Slot::Never) return fail("profile: bad hideWhen on '" + r.name + "'");
            r.hideWhenMask |= 1u << equipIndex(s);
        }
        r.inheritEquipment = m["inheritEquipment"].b(true);
        r.tintStrength = std::clamp(m["tintStrength"].f(0.65f), 0.0f, 1.0f);
        out.materials.push_back(r);
    }
    const Json& e = j["eyes"];
    out.eyeRecolor = e["recolor"].b(true);
    out.eyeGlow = e["glow"].b(true);
    out.eyeStrength = std::clamp(e["strength"].f(0.85f), 0.0f, 1.0f);
    const Json& s = j["springBones"];
    out.springEnabled = s["enabled"].b(true);
    out.stiffnessScale = s["stiffnessScale"].f(1);
    out.gravityScale = s["gravityScale"].f(1);
    out.dragScale = s["dragScale"].f(1);
    out.ikHands = j["ik"]["hands"].b(true);
    out.ikFeet = j["ik"]["feet"].b(true);
    return true;
}

const MaterialRule* AvatarProfile::find(const std::string& n) const {
    for (auto& m : materials)
        if (m.name == n) return &m;
    return nullptr;
}

bool EquipmentPalette::parse(const Json& j, EquipmentPalette& out, std::string* err) {
    out = EquipmentPalette{};
    if (!j.isObject()) { if (err) *err = "palette: expected an object"; return false; }
    out.fallback.cls = j["default"]["class"].str("cloth");
    out.fallback.color = parseColorJson(j["default"]["color"], {0.5f, 0.5f, 0.5f});
    for (const Json& b : j["bare"].items()) out.bareIds.insert(b.i());
    for (const auto& [key, v] : j["items"].members()) {
        EquipLook l;
        l.cls = v["class"].str(out.fallback.cls);
        l.color = parseColorJson(v["color"], out.fallback.color);
        out.items[std::atoi(key.c_str())] = l;
    }
    return true;
}

EquipLook EquipmentPalette::look(int id) const {
    auto it = items.find(id);
    if (it != items.end()) return it->second;
    // Unknown ids (DLC, other mods): param ids share the base item id across upgrade/variants in steps
    // of 100, so try the family before falling back.
    it = items.find(id - id % 100);
    return it != items.end() ? it->second : fallback;
}

bool EyeRules::parse(const Json& j, EyeRules& out, std::string* err) {
    out = EyeRules{};
    for (const Json& r : j["rules"].items()) {
        EyeRule e;
        e.name = r["name"].str();
        for (const Json& id : r["spEffects"].items()) e.spEffects.push_back(id.i());
        for (const Json& c : r["conditions"].items()) e.conditions.push_back(c.str());
        e.color = parseColorJson(r["color"], e.color);
        e.glow = r["glow"].b(true);
        e.intensity = r["intensity"].f(1.0f);
        e.priority = r["priority"].i(0);
        out.rules.push_back(e);
    }
    (void)err;
    return true;
}

const EyeRule* EyeRules::resolve(const std::set<int>& active, const std::set<std::string>& conditions) const {
    const EyeRule* best = nullptr;
    for (const auto& r : rules) {
        bool hit = std::any_of(r.spEffects.begin(), r.spEffects.end(), [&](int id) { return active.count(id) > 0; }) ||
                   std::any_of(r.conditions.begin(), r.conditions.end(), [&](const std::string& c) { return conditions.count(c) > 0; });
        if (hit && (!best || r.priority > best->priority)) best = &r;
    }
    return best;
}

bool isMaterialVisible(const MaterialRule& m, const std::array<bool, kEquipSlots>& equipped) {
    if (m.slot == Slot::Never) return false;
    if (m.slot != Slot::Always && !equipped[equipIndex(m.slot)]) return false;
    for (int s = 0; s < kEquipSlots; ++s)
        if ((m.hideWhenMask & (1u << s)) && equipped[s]) return false;
    return true;
}

std::vector<MeshState> resolveAppearance(const AvatarProfile& profile, const std::vector<MeshVariant>& meshes,
                                         const EquipmentState& equipment, const EquipmentPalette& palette,
                                         const EyeRule* eye) {
    std::array<bool, kEquipSlots> equipped{};
    for (int s = 0; s < kEquipSlots; ++s) equipped[s] = !palette.isBare(equipment.itemId[s]);

    // which variants exist per material, so we can fall back to "base" when the class is missing
    std::map<std::string, std::set<std::string>> variants;
    for (const auto& m : meshes) variants[m.material].insert(m.variant);

    std::vector<MeshState> out(meshes.size());
    for (size_t i = 0; i < meshes.size(); ++i) {
        const MeshVariant& mv = meshes[i];
        const MaterialRule* rule = profile.find(mv.material);
        MeshState& st = out[i];
        if (!rule) {  // material not in the profile: show base, untouched
            st.visible = mv.variant == "base";
            continue;
        }
        if (!isMaterialVisible(*rule, equipped)) continue;

        std::string wanted = "base";
        Vec3 tint{1, 1, 1};
        bool bound = rule->slot != Slot::Always && rule->slot != Slot::Never;
        if (bound && rule->inheritEquipment) {
            EquipLook look = palette.look(equipment.itemId[equipIndex(rule->slot)]);
            if (variants[mv.material].count(look.cls)) wanted = look.cls;
            float s = rule->tintStrength;
            tint = Vec3{1, 1, 1} * (1 - s) + look.color * s;
        }
        const bool irisEffect = rule->cls == "eye_iris" && eye && profile.eyeRecolor;
        // the builder emits a desaturated "effect" variant of the iris so the recolor keeps its detail
        if (irisEffect && variants[mv.material].count("effect")) wanted = "effect";
        st.visible = mv.variant == wanted;
        st.diffuseMultiplier = tint;

        if (rule->cls == "eye_iris" && eye) {
            float s = profile.eyeStrength;
            if (profile.eyeRecolor) st.diffuseMultiplier = Vec3{1, 1, 1} * (1 - s) + eye->color * s;
            if (profile.eyeGlow && eye->glow) {
                st.emissive = eye->color;
                st.emissiveIntensity = 2.0f * s * eye->intensity;
            }
        }
    }
    return out;
}

}  // namespace ervroid
