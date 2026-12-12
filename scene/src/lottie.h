// A Lottie animation drawn on the processor by ThorVG, inside the sandboxed renderer only.
#pragma once
#include <array>
#include <map>
#include <memory>
#include <string>
#include <vector>
namespace animelogon::scene {
class Lottie {
public:
    Lottie();
    ~Lottie();
    // Checks the JSON (no expressions, no external resources, bounded structure) and loads it.
    bool Open(const std::vector<uint8_t> &bytes, std::wstring *why);
    // Whether the file has a slot with this id that a value can be given to.
    bool HasSlot(const std::wstring &id) const;
    // Draws the frame at `time` seconds (looping) into width x height premultiplied BGRA pixels,
    // with the slots given values and the others as the file has them. Returns false on failure.
    bool Draw(const std::map<std::wstring, std::array<float, 4>> &slots, double time, int width, int height, std::wstring *why);
    const uint8_t *Pixels() const;
    // How often the pixels have been drawn anew: whoever copies them has them as long as this stays the same.
    uint64_t Drawings() const;
    float Width() const;
    float Height() const;
    float Duration() const;
    // Its frame rate, frames a second, as the file says.
    float FrameRate() const;
    // Its markers (Lottie's "markers": a comment naming a part, where it starts and how long it
    // lasts), as seconds from its start; those whose times do not read are left out.
    struct Marker {
        std::string name;  // UTF-8, as the file gives it
        double from = 0, to = 0;
    };
    const std::vector<Marker> &Markers() const;
private:
    struct State;
    std::unique_ptr<State> s_;
};
}  // namespace animelogon::scene
