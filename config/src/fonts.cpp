#include "fonts.h"

#include <windows.h>
#include <dwrite_3.h>
#include <sfc.h>
#include <shlobj.h>
#include <wrl/client.h>

#include <algorithm>

#include "animelogon/clock.h"
#include "animelogon/files.h"

#pragma comment(lib, "dwrite.lib")

using Microsoft::WRL::ComPtr;

namespace fonts {
namespace {

std::wstring Name(IDWriteLocalizedStrings *names, const wchar_t *locale) {
    UINT32 index = 0;
    BOOL exists = FALSE;
    if (FAILED(names->FindLocaleName(locale, &index, &exists)) || !exists) index = 0;
    UINT32 length = 0;
    if (FAILED(names->GetStringLength(index, &length))) return {};
    std::wstring s(length + 1, L'\0');
    if (FAILED(names->GetString(index, s.data(), length + 1))) return {};
    s.resize(length);
    return s;
}

// The file behind a family's face `index`, if it is a local file.
std::wstring FileOf(IDWriteFontFamily *family, UINT32 index) {
    ComPtr<IDWriteFont> font;
    ComPtr<IDWriteFontFace> face;
    UINT32 count = 1;
    ComPtr<IDWriteFontFile> file;
    if (FAILED(family->GetFont(index, &font)) || FAILED(font->CreateFontFace(&face)) ||
        FAILED(face->GetFiles(&count, &file)) || !file)
        return {};
    const void *key = nullptr;
    UINT32 keySize = 0;
    ComPtr<IDWriteFontFileLoader> loader;
    ComPtr<IDWriteLocalFontFileLoader> local;
    if (FAILED(file->GetReferenceKey(&key, &keySize)) || FAILED(file->GetLoader(&loader)) || FAILED(loader.As(&local)))
        return {};
    UINT32 length = 0;
    if (FAILED(local->GetFilePathLengthFromKey(key, keySize, &length))) return {};
    std::wstring path(length + 1, L'\0');
    if (FAILED(local->GetFilePathFromKey(key, keySize, path.data(), length + 1))) return {};
    path.resize(length);
    return path;
}

bool StartsWithNoCase(const std::wstring &s, const std::wstring &prefix) {
    return !prefix.empty() && s.size() >= prefix.size() &&
           CompareStringOrdinal(s.c_str(), (int)prefix.size(), prefix.c_str(), (int)prefix.size(), TRUE) == CSTR_EQUAL;
}

// A name out of a font file, to be shown as text: no control characters or slashes, a sensible length.
std::wstring Shown(std::wstring name) {
    name.erase(std::remove_if(name.begin(), name.end(), [](wchar_t c) { return c < 32 || c == 127; }), name.end());
    std::replace_if(name.begin(), name.end(), [](wchar_t c) { return c == L'\\' || c == L'/'; }, L'-');
    if (name.size() > 128) name.resize(128);
    while (!name.empty() && name.back() == L' ') name.pop_back();
    while (!name.empty() && name.front() == L' ') name.erase(name.begin());
    return name;
}

// Calls `read` with the fonts a font file's bytes hold and the name of their first family, in English
// where it has one. False when DirectWrite cannot read the bytes.
template <class Read>
bool WithFonts(const void *bytes, size_t size, Read read) {
    // A factory of its own, so that the loader registered here is seen by nothing else.
    ComPtr<IDWriteFactory5> write;
    ComPtr<IDWriteInMemoryFontFileLoader> loader;
    if (!bytes || size == 0 || size > UINT32_MAX ||
        FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_ISOLATED, __uuidof(IDWriteFactory5),
                                   reinterpret_cast<IUnknown **>(write.GetAddressOf()))) ||
        FAILED(write->CreateInMemoryFontFileLoader(&loader)) || FAILED(write->RegisterFontFileLoader(loader.Get())))
        return false;
    bool ok = false;
    {
        ComPtr<IDWriteFontFile> file;
        ComPtr<IDWriteFontSetBuilder1> builder;
        ComPtr<IDWriteFontSet> set;
        ComPtr<IDWriteFontCollection1> collection;
        ComPtr<IDWriteFontFamily1> first;
        ComPtr<IDWriteLocalizedStrings> names;
        // The fonts grouped into families as a text format looks them up (weight, width and slope), the
        // way the logon screen will.
        ok = SUCCEEDED(loader->CreateInMemoryFontFileReference(write.Get(), bytes, (UINT32)size, nullptr, &file)) &&
             SUCCEEDED(write->CreateFontSetBuilder(&builder)) && SUCCEEDED(builder->AddFontFile(file.Get())) &&
             SUCCEEDED(builder->CreateFontSet(&set)) && set->GetFontCount() > 0 &&
             SUCCEEDED(write->CreateFontCollectionFromFontSet(set.Get(), &collection)) &&
             collection->GetFontFamilyCount() > 0 && SUCCEEDED(collection->GetFontFamily(0, &first)) &&
             SUCCEEDED(first->GetFamilyNames(&names));
        if (ok) read(set.Get(), Shown(Name(names.Get(), L"en-us")));
    }
    write->UnregisterFontFileLoader(loader.Get());
    return ok;
}

// Whether font `index` of `set` may be passed on, by its OS/2 table's fsType, the fifth 16-bit number of it.
bool PassesOn(IDWriteFontSet *set, UINT32 index) {
    ComPtr<IDWriteFontFaceReference> reference;
    ComPtr<IDWriteFontFace3> face;
    const void *table = nullptr;
    void *context = nullptr;
    UINT32 size = 0;
    BOOL exists = FALSE;
    if (FAILED(set->GetFontFaceReference(index, &reference)) || FAILED(reference->CreateFontFace(&face)) ||
        FAILED(face->TryGetFontTable(DWRITE_MAKE_OPENTYPE_TAG('O', 'S', '/', '2'), &table, &size, &context, &exists)) || !exists)
        return true;
    const uint8_t *at = static_cast<const uint8_t *>(table);
    const bool may = size < 10 || MayPassOn((unsigned)at[8] << 8 | at[9]);
    face->ReleaseFontTable(context);
    return may;
}

// Whether Windows protects the file as its own, as it does the fonts it brings and no font installed since.
bool IsFromWindows(const std::wstring &file) {
    // Read from Windows' own folder, and only when asked: nothing else here needs it.
    static const auto isProtected = [] {
        const HMODULE sfc = LoadLibraryExW(L"sfc.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        return sfc ? reinterpret_cast<decltype(&SfcIsFileProtected)>(GetProcAddress(sfc, "SfcIsFileProtected")) : nullptr;
    }();
    // Where it cannot be asked, nothing is said of any font.
    return !isProtected || isProtected(nullptr, file.c_str());
}

}  // namespace

std::vector<Family> MachineFamilies() {
    std::vector<Family> out;
    ComPtr<IDWriteFactory> write;
    ComPtr<IDWriteFontCollection> collection;
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   reinterpret_cast<IUnknown **>(write.GetAddressOf()))) ||
        FAILED(write->GetSystemFontCollection(&collection)))
        return out;

    std::wstring perUser;
    PWSTR local = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local))) {
        perUser = std::wstring(local) + L"\\Microsoft\\Windows\\Fonts\\";
        CoTaskMemFree(local);
    }
    wchar_t locale[LOCALE_NAME_MAX_LENGTH] = L"en-US";
    GetUserDefaultLocaleName(locale, ARRAYSIZE(locale));

    for (UINT32 i = 0; i < collection->GetFontFamilyCount(); ++i) {
        ComPtr<IDWriteFontFamily> family;
        ComPtr<IDWriteLocalizedStrings> names;
        if (FAILED(collection->GetFontFamily(i, &family)) || FAILED(family->GetFamilyNames(&names))) continue;
        Family f{Name(names.Get(), locale), Name(names.Get(), L"en-us")};
        // A family named like a library file's id would read as that file (files.h).
        if (f.stored.empty() || f.stored[0] == L'@' || !animelogon::IsFontFamilyName(f.stored) ||
            animelogon::files::IsFileId(f.stored))
            continue;
        if (StartsWithNoCase(FileOf(family.Get(), 0), perUser)) continue;
        if (f.name.empty()) f.name = f.stored;
        out.push_back(std::move(f));
    }
    std::sort(out.begin(), out.end(), [](const Family &a, const Family &b) {
        return CompareStringEx(LOCALE_NAME_USER_DEFAULT, LINGUISTIC_IGNORECASE, a.name.c_str(), -1, b.name.c_str(), -1,
                               nullptr, nullptr, 0) == CSTR_LESS_THAN;
    });
    return out;
}

std::wstring FamilyOf(const void *bytes, size_t size) {
    std::wstring family;
    WithFonts(bytes, size, [&](IDWriteFontSet *, const std::wstring &name) { family = name; });
    return family;
}

FileInfo Describe(const void *bytes, size_t size) {
    FileInfo info;
    WithFonts(bytes, size, [&](IDWriteFontSet *set, const std::wstring &name) {
        info.family = name;
        for (UINT32 i = 0; i < set->GetFontCount(); ++i) {
            ComPtr<IDWriteLocalizedStrings> names;
            BOOL exists = FALSE;
            std::wstring style;
            if (SUCCEEDED(set->GetPropertyValues(i, DWRITE_FONT_PROPERTY_ID_WEIGHT_STRETCH_STYLE_FACE_NAME, &exists, &names)) && exists)
                style = Shown(Name(names.Get(), L"en-us"));
            if (i == 0) info.style = style;
            else if (info.style != style) info.style.clear();
            info.mayPassOn = info.mayPassOn && PassesOn(set, i);
        }
    });
    return info;
}

std::vector<std::wstring> NotFromWindows(const std::vector<std::wstring> &families) {
    std::vector<std::wstring> out;
    ComPtr<IDWriteFactory> write;
    ComPtr<IDWriteFontCollection> collection;
    if (families.empty() ||
        FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   reinterpret_cast<IUnknown **>(write.GetAddressOf()))) ||
        FAILED(write->GetSystemFontCollection(&collection)))
        return out;
    wchar_t locale[LOCALE_NAME_MAX_LENGTH] = L"en-US";
    GetUserDefaultLocaleName(locale, ARRAYSIZE(locale));
    for (const std::wstring &wanted : families) {
        UINT32 index = 0;
        BOOL exists = FALSE;
        ComPtr<IDWriteFontFamily> family;
        ComPtr<IDWriteLocalizedStrings> names;
        if (FAILED(collection->FindFamilyName(wanted.c_str(), &index, &exists)) || !exists ||
            FAILED(collection->GetFontFamily(index, &family)) || FAILED(family->GetFamilyNames(&names)))
            continue;
        bool windows = false;
        for (UINT32 i = 0; !windows && i < family->GetFontCount(); ++i) {
            const std::wstring file = FileOf(family.Get(), i);
            windows = !file.empty() && IsFromWindows(file);
        }
        if (windows) continue;
        const std::wstring name = Shown(Name(names.Get(), locale));
        out.push_back(name.empty() ? wanted : name);
    }
    return out;
}

}  // namespace fonts
