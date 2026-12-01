#include "ervroid/skeleton.hpp"

namespace ervroid {

int Skeleton::add(const std::string& name, int parent, const Transform& local) {
    names.push_back(name);
    parents.push_back(parent);
    restLocal.push_back(local);
    int idx = static_cast<int>(names.size()) - 1;
    index_[name] = idx;
    return idx;
}

int Skeleton::find(const std::string& name) const {
    auto it = index_.find(name);
    return it == index_.end() ? -1 : it->second;
}

bool Skeleton::finalize(std::string* err) {
    index_.clear();
    if (parents.size() != names.size() || restLocal.size() != names.size()) {
        if (err) *err = "skeleton arrays differ in length";
        return false;
    }
    for (size_t i = 0; i < names.size(); ++i) {
        if (parents[i] >= static_cast<int>(i)) {
            if (err) *err = "bone '" + names[i] + "' appears before its parent";
            return false;
        }
        if (restLocal[i].s <= 0.0f) {
            if (err) *err = "bone '" + names[i] + "' has non-positive scale";
            return false;
        }
        index_[names[i]] = static_cast<int>(i);
    }
    return true;
}

void Skeleton::localToWorld(const std::vector<Transform>& local, std::vector<Transform>& world) const {
    world.resize(local.size());
    for (size_t i = 0; i < local.size(); ++i) {
        int p = parents[i];
        world[i] = p < 0 ? local[i] : world[p] * local[i];
    }
}

std::vector<Transform> Skeleton::restWorld() const {
    std::vector<Transform> w;
    localToWorld(restLocal, w);
    return w;
}

bool Skeleton::isDescendant(int bone, int ancestor) const {
    for (int b = bone; b >= 0; b = parents[b])
        if (b == ancestor) return true;
    return false;
}

}  // namespace ervroid
