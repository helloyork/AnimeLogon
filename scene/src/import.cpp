// Inside the sandboxed renderer: a package's pictures become textures, its Lottie files are checked
// and its shaders compiled, so that the library holds only what scene.exe can use directly.
//
// A picture is kept no larger than it is needed: its fully transparent margins are cut away, and a
// picture with more detail than any screen will show of it is made smaller. The texture records
// where its pixels sit in the picture as the author made it (texture.h), so the scene is laid out
// and drawn exactly as before.
#include "renderer.h"
#include "lottie.h"
#include "texencode.h"
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include "animelogon/bitmap.h"
#include "animelogon/text.h"
#include "animelogon/texture.h"
using Microsoft::WRL::ComPtr;
namespace animelogon::scene {
namespace sg = scenegraph;
namespace {
bool Fail(std::wstring *why, const std::wstring &s) { if (why) *why = s; return false; }
bool Ends(const std::wstring &s, const wchar_t *suffix) {
    const size_t n = wcslen(suffix);
    if (s.size() < n) return false;
    for (size_t i = 0; i < n; ++i) if (towlower(s[s.size() - n + i]) != suffix[i]) return false;
    return true;
}

// COM for the length of a call, unless the thread has it already.
struct Com {
    const bool started = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
    ~Com() { if (started) CoUninitialize(); }
};

// A PNG or JPEG opened for reading, its size known.
struct Opened {
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    UINT width = 0, height = 0;
};
bool Open(const std::vector<uint8_t> &bytes, Opened *o, std::wstring *why) {
    if (bytes.empty() || bytes.size() > sg::kMaxPictureBytes) return Fail(why, L"picture is empty or too large");
    GUID container{};
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&o->factory))) ||
        FAILED(o->factory->CreateStream(&o->stream)) ||
        FAILED(o->stream->InitializeFromMemory(const_cast<BYTE *>(bytes.data()), (DWORD)bytes.size())) ||
        FAILED(o->factory->CreateDecoderFromStream(o->stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &o->decoder)) ||
        FAILED(o->decoder->GetContainerFormat(&container)))
        return Fail(why, L"picture cannot be read");
    if (container != GUID_ContainerFormatPng && container != GUID_ContainerFormatJpeg) return Fail(why, L"pictures are PNG or JPEG");
    if (FAILED(o->decoder->GetFrame(0, &o->frame)) || FAILED(o->frame->GetSize(&o->width, &o->height)) || !o->width || !o->height ||
        o->width > texture::kMaxPictureSide || o->height > texture::kMaxPictureSide || (uint64_t)o->width * o->height > 128ull * 1024 * 1024)
        return Fail(why, L"picture is too large");
    return true;
}

// Straight-alpha BGRA pixels of a picture, and the picture's own size, which is larger when the
// picture was scaled down (keeping its shape) to what a texture may be.
struct Pixels {
    uint32_t width = 0, height = 0, ownWidth = 0, ownHeight = 0;
    std::vector<uint8_t> bgra;
};
bool Decode(const std::vector<uint8_t> &bytes, Pixels *out, std::wstring *why) {
    Com com;
    Opened o;
    if (!Open(bytes, &o, why)) return false;
    UINT w = o.width, h = o.height;
    ComPtr<IWICFormatConverter> converter;
    if (FAILED(o.factory->CreateFormatConverter(&converter)) ||
        FAILED(converter->Initialize(o.frame.Get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)))
        return Fail(why, L"picture cannot be converted");
    ComPtr<IWICBitmapSource> source = converter;
    if (w > texture::kMaxSide || h > texture::kMaxSide) {
        const double s = std::min((double)texture::kMaxSide / w, (double)texture::kMaxSide / h);
        const UINT nw = std::max(1u, (UINT)(w * s)), nh = std::max(1u, (UINT)(h * s));
        ComPtr<IWICBitmapScaler> scaler;
        if (FAILED(o.factory->CreateBitmapScaler(&scaler)) ||
            FAILED(scaler->Initialize(converter.Get(), nw, nh, WICBitmapInterpolationModeHighQualityCubic)))
            return Fail(why, L"picture cannot be scaled");
        source = scaler;
        w = nw; h = nh;
    }
    out->bgra.resize((size_t)w * h * 4);
    if (FAILED(source->CopyPixels(nullptr, w * 4, (UINT)out->bgra.size(), out->bgra.data()))) return Fail(why, L"picture cannot be decoded");
    out->width = w; out->height = h; out->ownWidth = o.width; out->ownHeight = o.height;
    return true;
}

// The smallest rectangle holding every pixel that is not fully transparent, with a margin of
// transparent pixels kept around it so that filtering at its edges blends with transparency as the
// whole picture would. Empty when the picture is transparent throughout.
struct Rect {
    uint32_t x = 0, y = 0, width = 0, height = 0;
};
Rect Visible(const Pixels &p) {
    constexpr uint32_t kMargin = 4;
    uint32_t x0 = p.width, y0 = p.height, x1 = 0, y1 = 0;
    for (uint32_t y = 0; y < p.height; ++y) {
        const uint8_t *row = &p.bgra[(size_t)y * p.width * 4];
        for (uint32_t x = 0; x < p.width; ++x)
            if (row[x * 4 + 3]) { x0 = std::min(x0, x); x1 = std::max(x1, x + 1); y0 = std::min(y0, y); y1 = std::max(y1, y + 1); }
    }
    if (x1 <= x0 || y1 <= y0) return {};
    x0 = x0 > kMargin ? x0 - kMargin : 0;
    y0 = y0 > kMargin ? y0 - kMargin : 0;
    x1 = std::min(p.width, x1 + kMargin);
    y1 = std::min(p.height, y1 + kMargin);
    return {x0, y0, x1 - x0, y1 - y0};
}

// A smaller copy (tw x th) of a part of straight-alpha BGRA pixels: each new pixel is the average of
// the area it covers, weighted by coverage so that transparent pixels do not darken the edges.
std::vector<uint8_t> Shrink(const Pixels &p, Rect r, uint32_t tw, uint32_t th) {
    struct Tap { uint32_t at; float weight; };
    // The source columns (or rows) each new one covers, with how much of each.
    auto taps = [](uint32_t from, uint32_t to) {
        std::vector<std::vector<Tap>> out(to);
        const double step = (double)from / to;
        for (uint32_t i = 0; i < to; ++i) {
            const double a = i * step, b = (i + 1) * step;
            for (uint32_t s = (uint32_t)a; s < from && s < b; ++s) {
                const double w = std::min(b, s + 1.0) - std::max(a, (double)s);
                if (w > 0) out[i].push_back({s, (float)(w / step)});
            }
        }
        return out;
    };
    const auto columns = taps(r.width, tw), rows = taps(r.height, th);
    std::vector<uint8_t> out((size_t)tw * th * 4);
    std::vector<float> line((size_t)tw * 4), sum((size_t)tw * 4);
    for (uint32_t y = 0; y < th; ++y) {
        std::fill(sum.begin(), sum.end(), 0.f);
        for (const Tap &row : rows[y]) {
            const uint8_t *src = &p.bgra[((size_t)(r.y + row.at) * p.width + r.x) * 4];
            for (uint32_t x = 0; x < tw; ++x) {
                float b = 0, g = 0, red = 0, a = 0;
                for (const Tap &c : columns[x]) {
                    const uint8_t *q = src + (size_t)c.at * 4;
                    const float k = c.weight * q[3];
                    b += k * q[0]; g += k * q[1]; red += k * q[2]; a += c.weight * q[3];
                }
                float *l = &line[(size_t)x * 4];
                l[0] = b; l[1] = g; l[2] = red; l[3] = a;
            }
            for (size_t i = 0; i < sum.size(); ++i) sum[i] += row.weight * line[i];
        }
        uint8_t *dst = &out[(size_t)y * tw * 4];
        for (uint32_t x = 0; x < tw; ++x) {
            const float *s = &sum[(size_t)x * 4];
            const float a = s[3];
            for (int c = 0; c < 3; ++c) dst[x * 4 + c] = a > 0 ? (uint8_t)std::clamp(std::lround(s[c] / a), 0L, 255L) : 0;
            dst[x * 4 + 3] = (uint8_t)std::clamp(std::lround(a), 0L, 255L);
        }
    }
    return out;
}

// Turns a decoded picture into a texture no larger than it is needed. `most` is the most screen
// pixels one of the picture's own pixels can cover (sg::MostScreenPixels), 0 when unknown; `cut`
// says whether transparent margins may be cut away, `shrink` whether a picture with more detail
// than that may be made smaller.
bool Fitted(ID3D11Device *device, const Pixels &p, TextureKind kind, bool cut, bool shrink, double most, std::vector<uint8_t> *tex,
            std::wstring *why) {
    Rect r{0, 0, p.width, p.height};
    if (cut) {
        // Worth it only when it takes away a noticeable part.
        const Rect v = Visible(p);
        if (v.width && (uint64_t)v.width * v.height * 20 < (uint64_t)p.width * p.height * 19) r = v;
    }
    // Where the kept pixels sit in the picture's own pixels.
    const double sx = (double)p.ownWidth / p.width, sy = (double)p.ownHeight / p.height;
    PictureRegion region;
    region.pictureWidth = p.ownWidth; region.pictureHeight = p.ownHeight;
    region.x = (uint32_t)std::floor(r.x * sx); region.y = (uint32_t)std::floor(r.y * sy);
    region.width = std::min(p.ownWidth, (uint32_t)std::ceil((r.x + r.width) * sx)) - region.x;
    region.height = std::min(p.ownHeight, (uint32_t)std::ceil((r.y + r.height) * sy)) - region.y;
    // No more pixels than the most a screen shows of them (a picture larger than a texture may be
    // was already decoded smaller).
    uint32_t tw = r.width, th = r.height;
    if (const double share = sg::KeptShare(most); shrink && share < 1) {
        tw = std::max(1u, std::min(r.width, (uint32_t)std::ceil(region.width * share)));
        th = std::max(1u, std::min(r.height, (uint32_t)std::ceil(region.height * share)));
    }
    const bool whole = r.width == p.width && r.height == p.height && tw == r.width && th == r.height &&
                       p.ownWidth == p.width && p.ownHeight == p.height;
    if (tw == r.width && th == r.height)
        return EncodeTexture(device, &p.bgra[((size_t)r.y * p.width + r.x) * 4], tw, th, (size_t)p.width * 4, kind, tex, why,
                             whole ? nullptr : &region);
    const std::vector<uint8_t> smaller = Shrink(p, r, tw, th);
    return EncodeTexture(device, smaller.data(), tw, th, (size_t)tw * 4, kind, tex, why, &region);
}

// The video memory a texture file's levels take.
uint64_t LevelBytes(const std::vector<uint8_t> &tex) {
    texture::Info info;
    return texture::Read(tex.data(), tex.size(), &info, nullptr, nullptr) ? tex.size() - texture::HeaderBytes(info) : tex.size();
}
}  // namespace

bool Import(ID3D11Device *device, Files package, Files *library, std::wstring *why, int screenWidth, int screenHeight) {
    const File *xml = sg::Find(package, L"scene.xml");
    sg::Document d;
    if (!xml || !sg::Parse(std::string_view((const char *)xml->bytes.data(), xml->bytes.size()), sg::Mode::Package, &d, why)) return false;
    const auto names = sg::StoredNames(d);  // in asset order, a frame sequence's frames in order

    // Every file's own size, read from headers, and the Lottie files checked, before any picture is
    // decoded: how large each picture can appear decides how much of it to keep.
    std::map<std::wstring, sg::Size> sizes;
    for (const auto &a : d.assets) {
        for (const auto &file : a.files) {
            const File *f = sg::Find(package, file);
            if (a.kind == sg::AssetKind::Video) {
                int w = 0, h = 0;
                if (const File *poster = sg::Find(package, L"poster.bmp");
                    poster && bitmap::ReadSize(poster->bytes.data(), poster->bytes.size(), poster->bytes.size(), &w, &h))
                    sizes[file] = {(double)w, (double)h};
                continue;
            }
            if (!f) continue;  // reported below
            if (a.kind == sg::AssetKind::Lottie) {
                Lottie check;
                if (f->bytes.size() > sg::kMaxLottieBytes || !check.Open(f->bytes, why)) return Fail(why, file + L": " + (why ? *why : L""));
                sizes[file] = {check.Width(), check.Height()};
            } else if (a.kind == sg::AssetKind::Image || a.kind == sg::AssetKind::Mask || a.kind == sg::AssetKind::Frames) {
                if (Ends(file, L".tex")) {
                    texture::Info info;
                    if (texture::Read(f->bytes.data(), f->bytes.size(), &info, nullptr, nullptr))
                        sizes[file] = {(double)info.PictureWidth(), (double)info.PictureHeight()};
                } else {
                    Com com;
                    Opened o;
                    if (Open(f->bytes, &o, nullptr)) sizes[file] = {(double)o.width, (double)o.height};
                }
            }
        }
    }
    sg::Rigs rigs;
    if (!sg::ReadRigs(d, [&](const std::wstring &file, std::vector<uint8_t> *bytes) {
            const File *f = sg::Find(package, file);
            if (f) *bytes = f->bytes;
            return f != nullptr;
        }, &rigs, why)) return false;
    // A mesh over a picture of another shape would bend it askew.
    std::function<bool(const sg::Node &)> shaped = [&](const sg::Node &n) {
        const auto *id = n.Find(L"rig"), *source = n.Find(L"source");
        const sg::Asset *a = id && source ? d.FindAsset(*source) : nullptr;
        if (const auto it = a ? sizes.find(a->files.front()) : sizes.end(); it != sizes.end() && it->second.w > 0 && it->second.h > 0) {
            const rig::Mesh &mesh = rigs.at(*id)->mesh;
            const double side = std::max(it->second.w, it->second.h), off = 0.005 * rig::kUnits;
            if (std::abs(mesh.width - rig::kUnits * it->second.w / side) > off || std::abs(mesh.height - rig::kUnits * it->second.h / side) > off)
                return Fail(why, Format(L"line %d: the rig %s was made for a picture of another shape", n.line, id->c_str()));
        }
        for (const auto &c : n.children) if (!shaped(c)) return false;
        return true;
    };
    for (const auto &n : d.nodes) if (!shaped(n)) return false;
    // A 4K screen, and this PC's largest when it is larger.
    std::vector<sg::Size> screens{{3840, 2160}};
    if (screenWidth > 0 && screenHeight > 0) screens.push_back({(double)screenWidth, (double)screenHeight});
    const auto most = sg::MostScreenPixels(d, [&](const std::wstring &file) {
        const auto it = sizes.find(file);
        return it == sizes.end() ? sg::Size{} : it->second;
    }, screens);

    // A file goes as soon as the last picture of it is made: the files of a large scene, its textures and the
    // picture being made would not fit the memory this process may have.
    std::map<std::wstring, int> uses;
    for (const auto &a : d.assets) for (const auto &file : a.files) ++uses[file];
    const auto used = [&](const std::wstring &file) {
        std::vector<uint8_t> bytes;
        for (auto &f : package) if (f.name == file) {
            if (--uses[file]) bytes = f.bytes;
            else bytes = std::move(f.bytes);
        }
        return bytes;
    };
    size_t next = 0;
    Files out;
    uint64_t textureBytes = 0;
    auto picture = [&](const sg::Asset &a, const std::wstring &file, const std::wstring &stored) {
        const File *f = sg::Find(package, file);
        if (!f) return Fail(why, L"missing scene file " + file);
        std::vector<uint8_t> tex;
        if (Ends(file, L".tex")) {
            // Already a texture, as a scene exported from the library carries it: checked, not decoded.
            texture::Info info;
            if (!texture::Read(f->bytes.data(), f->bytes.size(), &info, nullptr, why)) return Fail(why, file + L": " + *why);
            const bool fits = a.kind == sg::AssetKind::Mask ? info.format == texture::Format::Bc4 : info.format != texture::Format::Bc4;
            if (!fits) return Fail(why, file + L" is the wrong kind of texture");
            // A mask lies over its node's whole box, so it is always kept whole.
            if (a.kind == sg::AssetKind::Mask && !info.Whole()) return Fail(why, file + L" is the wrong kind of texture");
            tex = used(file);
        } else {
            Pixels p;
            if (!Decode(used(file), &p, why)) return Fail(why, file + L": " + *why);
            const TextureKind kind = a.kind == sg::AssetKind::Mask ? TextureKind::Mask : a.exact ? TextureKind::Exact : TextureKind::Color;
            if (kind == TextureKind::Mask) {
                if (!EncodeTexture(device, p.bgra.data(), p.width, p.height, (size_t)p.width * 4, kind, &tex, why)) return Fail(why, file + L": " + *why);
            } else {
                // A picture marked exact keeps every pixel it shows, so it is only cut, never made smaller.
                const auto it = most.find(file);
                if (!Fitted(device, p, kind, true, !a.exact, it == most.end() ? 0 : it->second, &tex, why)) return Fail(why, file + L": " + *why);
            }
        }
        textureBytes += LevelBytes(tex);
        out.push_back({stored, std::move(tex)});
        return true;
    };
    for (const auto &a : d.assets) {
        switch (a.kind) {
        case sg::AssetKind::Image: case sg::AssetKind::Mask: case sg::AssetKind::Frames:
            for (const auto &file : a.files) {
                if (next >= names.size() || names[next].first != file) return Fail(why, L"scene files out of step");
                if (!picture(a, file, names[next++].second)) return false;
            }
            break;
        case sg::AssetKind::Video: {
            ++next;
            // The importer decodes the video outside and hands over its first frame.
            const File *poster = sg::Find(package, L"poster.bmp");
            int w = 0, h = 0;
            if (!poster || !bitmap::ReadSize(poster->bytes.data(), poster->bytes.size(), poster->bytes.size(), &w, &h))
                return Fail(why, L"the video's first frame is missing");
            std::vector<uint8_t> tex;
            if (!EncodeTexture(device, poster->bytes.data() + bitmap::kHeaderBytes, (uint32_t)w, (uint32_t)h, (size_t)w * 4, TextureKind::Color, &tex, why))
                return false;
            textureBytes += LevelBytes(tex);
            out.push_back({sg::PosterName(a), std::move(tex)});
            break;
        }
        case sg::AssetKind::Lottie: {
            const auto &[file, stored] = names[next++];
            const File *f = sg::Find(package, file);
            if (!f || f->bytes.size() > sg::kMaxLottieBytes) return Fail(why, L"missing or too large Lottie file " + file);
            out.push_back({stored, f->bytes});  // checked above
            break;
        }
        case sg::AssetKind::Rig: {
            const auto &[file, stored] = names[next++];
            out.push_back({stored, sg::Find(package, file)->bytes});  // checked above
            break;
        }
        case sg::AssetKind::Sound:
            // Decoded by the importer itself and never drawn: the renderer has no use for it.
            ++next;
            break;
        case sg::AssetKind::LayerShader: case sg::AssetKind::EffectShader: {
            const auto &[file, stored] = names[next++];
            const File *f = sg::Find(package, file);
            if (!f || f->bytes.size() > sg::kMaxShaderBytes) return Fail(why, L"missing or too large shader " + file);
            std::vector<uint8_t> bytecode;
            if (!CompileShader(std::string_view((const char *)f->bytes.data(), f->bytes.size()), &bytecode, why)) return Fail(why, file + L": " + *why);
            out.push_back({stored, f->bytes});
            out.push_back({sg::CompiledName(a), std::move(bytecode)});
            break;
        }
        }
    }
    if (textureBytes > sg::kMaxTextureBytes)
        return Fail(why, Format(L"the scene's textures take %llu MB of video memory, more than %llu MB", textureBytes >> 20, (unsigned long long)(sg::kMaxTextureBytes >> 20)));
    sg::Document stored;
    if (!sg::Stored(d, &stored, why)) return false;
    const std::string text = sg::Write(stored);
    out.insert(out.begin(), File{L"scene.xml", {text.begin(), text.end()}});
    *library = std::move(out);
    return true;
}
}  // namespace animelogon::scene
