#pragma once
#include <string>
#include <unordered_map>
#include <vector>

#include "ervroid/math.hpp"

namespace ervroid {

// Bones are stored parent-before-child (validated on finalize()).
struct Skeleton {
    std::vector<std::string> names;
    std::vector<int> parents;
    std::vector<Transform> restLocal;

    int add(const std::string& name, int parent, const Transform& local);
    int find(const std::string& name) const;
    size_t size() const { return names.size(); }
    bool finalize(std::string* err = nullptr);  // validates ordering, builds the name index

    void localToWorld(const std::vector<Transform>& local, std::vector<Transform>& world) const;
    std::vector<Transform> restWorld() const;
    bool isDescendant(int bone, int ancestor) const;

private:
    std::unordered_map<std::string, int> index_;
};

}  // namespace ervroid
