#pragma once
#include <memory>
#include <string>

namespace ervroid {

// Owns the loaded avatar and runs the per-frame pipeline from the game's frame hook.
class Mod {
public:
    static Mod& instance();
    void start(const std::wstring& modDir);  // called once from the loader thread
    void tick(float dt);                      // called from the frame hook

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace ervroid
