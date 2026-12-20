#include "animelogon/material.h"

#include <algorithm>

namespace animelogon::material {

namespace {

using skin::Control;
using skin::PresetField;

PresetField Number(const wchar_t *id, const wchar_t *label, const wchar_t *detail, const wchar_t *fallback, double min, double max, double step,
                   const wchar_t *unit, bool none = false) {
    PresetField f;
    f.id = id, f.label = label, f.detail = detail, f.fallback = fallback;
    f.min = min, f.max = max, f.step = step, f.unit = unit, f.zeroNone = none;
    return f;
}

PresetField Other(const wchar_t *id, const wchar_t *label, const wchar_t *detail, const wchar_t *fallback, Control control) {
    PresetField f;
    f.id = id, f.label = label, f.detail = detail, f.fallback = fallback, f.control = control;
    return f;
}

std::vector<Material> Table() {
    // What is under it, blurred and more vivid, with a base colour over it.
    Material acrylic;
    acrylic.id = L"acrylic", acrylic.label = L"亚克力";
    acrylic.vivid = true;
    acrylic.paint.strength = {L"tint", 0.4};
    acrylic.sheen = 0.07;
    acrylic.fields = {Number(L"tint", L"底色浓度", L"材质为亚克力时，盖在模糊画面上的底色有多浓。", L"0.4", 0, 1, 0.01, L"percent")};

    // Glass that is almost not there.
    Material clear;
    clear.id = L"clear", clear.label = L"通透玻璃";
    clear.vivid = true;
    clear.paint.color = L"rgb(255 255 255 / 0.1)";
    clear.edge = 2.4, clear.sheen = 0.16;

    // A thick piece of clear glass, whose bevel bends what is under it and catches the light.
    Material liquid;
    liquid.id = L"liquid", liquid.label = L"液态玻璃";
    liquid.vivid = true;
    liquid.paint.strength = {L"glass-tint", 0.3};
    liquid.soft = 0.1;
    liquid.bevel = Bevel{{L"refraction", 1.0}, {L"bevel", 1.0}, {L"dispersion", 0.3}};
    liquid.edge = 6.5, liquid.sheen = 0.1;
    liquid.lit = true;
    liquid.fields = {
        Number(L"refraction", L"折射强度", L"材质为液态玻璃时，边缘把下方画面弯折多少；为 0 时不弯折。", L"1", 0, 2, 0.01, L"percent", true),
        Number(L"bevel", L"折射宽度", L"材质为液态玻璃时，从边缘向内弯折画面的范围。", L"1", 0.2, 3, 0.01, L"percent"),
        Number(L"dispersion", L"色散", L"材质为液态玻璃时，边缘处红、蓝两色错开的程度。", L"0.3", 0, 1, 0.01, L"percent", true),
        Number(L"glass_tint", L"底色浓度", L"材质为液态玻璃时，盖在下方画面上的底色有多浓。", L"0.3", 0, 1, 0.01, L"percent"),
    };

    // A milky card.
    Material light;
    light.id = L"light", light.label = L"浅色亚克力";
    light.vivid = true;
    light.paint.color = L"rgb(246 247 250 / 0.8)";
    light.edge = 4.3, light.sheen = 0.3;
    light.ink = L"ink";
    light.fields = {Other(L"ink", L"浅色卡片文字颜色", L"材质为浅色亚克力时，原本跟随「颜色」的文字和图形改用这个颜色。", L"#16181D", Control::Color)};

    Material color;
    color.id = L"color", color.label = L"纯色";

    Material gradient;
    gradient.id = L"gradient", gradient.label = L"渐变";
    gradient.paint.kind = Paint::Kind::Gradient;
    gradient.chosen = true;
    gradient.fields = {
        Other(L"colors", L"渐变颜色", L"渐变的各个颜色及其位置。", L"#8FD3FF 0%, #C6B9FF 50%, #F3A6FF 100%", Control::Colors),
        Number(L"angle", L"渐变角度", L"0 度自下而上，90 度自左向右。", L"135", 0, 360, 1, L"degrees"),
    };

    Material picture;
    picture.id = L"picture", picture.label = L"图片";
    picture.through = false;
    picture.chosen = true;
    picture.paint.kind = Paint::Kind::Picture;
    picture.fields = {
        Other(L"picture", L"图片", L"铺满底板。所选图片也会显示在开机登录界面上。", L"", Control::Picture),
        Number(L"picture_blur", L"图片模糊", L"相对于组件大小；为 0 时不模糊。", L"0", 0, 2, 0.01, L"em", true),
        Number(L"picture_dim", L"图片亮度", L"", L"1", 0.1, 1, 0.01, L"percent"),
    };

    return {std::move(acrylic), std::move(clear), std::move(liquid), std::move(light), std::move(color), std::move(gradient), std::move(picture)};
}

}  // namespace

const std::vector<Material> &All() {
    static const std::vector<Material> all = Table();
    return all;
}

const Material *Find(std::wstring_view id) {
    const std::vector<Material> &all = All();
    const auto at = std::find_if(all.begin(), all.end(), [&](const Material &m) { return id == m.id; });
    return at == all.end() ? nullptr : &*at;
}

bool ForThemes(std::wstring_view id) {
    const Material *m = Find(id);
    return m && !m->chosen;
}

const Material &Plain() {
    static const Material &plain = *Find(L"color");
    return plain;
}

const Material &Of(std::wstring_view id) {
    const Material *m = Find(id);
    return m ? *m : Plain();
}

std::vector<std::wstring> Uses(const Material &m) {
    std::vector<std::wstring> out;
    // A gradient covers the colour; a picture leaves it to be seen until one is chosen.
    if (!m.paint.color && m.paint.kind != Paint::Kind::Gradient) out.push_back(L"color");
    if (m.through) out.push_back(L"blur");
    if (m.through && m.vivid) out.push_back(L"saturation");
    return out;
}

}  // namespace animelogon::material
