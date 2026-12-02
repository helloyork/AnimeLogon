"""Makes res/places/places.bin, the places the settings app searches and components read, from GeoNames.

AnimeLogon carries about 40,000 places -- every one of 15,000 people or more, and every seat of government
(GeoNames feature codes PPLC, PPLA, PPLA2) -- each with its names in Simplified Chinese, Traditional
Chinese, Japanese and English, coordinates, population, country, first-level region and IANA time zone.
The data is GeoNames' (https://www.geonames.org/, CC BY 4.0). A maintainer runs this script when the list
should be brought up to date; the build never does, it only copies the file this writes
(common/include/animelogon/places.h reads it).

    python tools/places/places.py <folder> [--out res/places/places.bin] [--review review.tsv]

<folder> holds four files from https://download.geonames.org/export/dump/: cities5000.zip,
alternateNamesV2.zip, admin1CodesASCII.txt and countryInfo.txt. It runs on Windows alone: Simplified and
Traditional Chinese are converted with LCMapStringEx, as AnimeLogon's search converts what is typed, and
the file is compressed with the Compression API (LZMS), which AnimeLogon decompresses it with. --review
writes the names chosen for the largest places, with every name GeoNames has for them, to check by eye.

How the names are chosen
------------------------
English: GeoNames' preferred English name where it has one (Cologne, New York), else the place's own name;
the own name (Köln) and its ASCII form (Koln) are kept to search by.

Chinese: GeoNames' Chinese names are few (Simplified for about a quarter of these places), are often in
the other script whatever their language code says (New York's zh name is Traditional), and are
sometimes wrong (Kunshan has 「玉山」 among them). So the script of each name is read from the name itself,
with Windows' conversion: a name that conversion to Simplified leaves alone is written in Simplified, one
that conversion to Traditional leaves alone in Traditional, one both leave alone in either. The names
vote: each Chinese name, and each Japanese name in kanji alone, counts for its Simplified form as shown
(below); a name GeoNames prefers, or one written as a city's (「江阴市」), counts twice; a subdistrict's,
town's or village's name (「澄江街道」) only where the place has no other. The form with the most votes
wins, the shorter of two with as many. The place's Simplified name is then one of its names of that form
written in Simplified, else the Traditional one converted; its Traditional name the other way round. A
city's name drops 「市」 or 「区」 (「昆山市」 is 「昆山」) as long as two characters are left (「津市」 stays).
Regions of China drop the suffix of their kind, so that 「浙江省」, 「天津市」 and 「西藏自治区」 are 「浙江」,
「天津」 and 「西藏」. Region and country names are otherwise as GeoNames has them in each language, Hong
Kong's, Macao's and Taiwan's included. A place of Japan or Korea without a Chinese name takes its
Japanese name's kanji, in their traditional forms (SHINJITAI), as Chinese writes those places.

Japanese: the name GeoNames marks as the short one, else the preferred one, else the first it lists,
written in kanji or kana (not romanized; a reading in hiragana last), without 「市」 for a city as in
Chinese. A place of China, Taiwan, Hong Kong or Macao takes its Traditional name where it has no Japanese
one, or one half in katakana (「イ坊」 for 濰坊), as Japanese writes those places in kanji.

CORRECTIONS below overrides any of these, by GeoNames id, for names found wrong; most are among the
largest places of China, Japan and the world.

The file
--------
The text in HEADER below, up to its first NUL byte (who made the file, from what, under which licence);
then the size of the data uncompressed (u32); then the data, compressed with the Compression API's LZMS in
its buffer mode (CreateCompressor and Compress, without COMPRESS_RAW), to the end of the file.

The data. A number is an unsigned LEB128 varint (7 bits a byte, the lowest first, the top bit set on
every byte but the last); a signed one is zigzagged first (0, -1, 1, -2 as 0, 1, 2, 3). A string is UTF-8
ended by a NUL byte; an empty one is the NUL alone.
    "ALPL" (4 bytes), then the numbers: version (1), zones, countries, regions, places
    zones x string                IANA time zone names
    countries x 5 strings         ISO 3166 code (CN), then its names in zh-Hans, zh-Hant, ja, en
    regions x 2 numbers           its country (an index into countries), how many places it has
    regions x 4 strings           its names in zh-Hans, zh-Hant, ja, en; all four empty for the
                                  places of a country in no first-level region
    then the places, region by region in that order, each region's most populous first, field by
    field (each field for every place before the next field):
    latitude, longitude           signed, x 10^4, each the difference from the place before's (from 0
                                  for the first)
    population                    a region's first place's, then each place's difference from the one
                                  before it in the region (never negative: they come most populous first)
    zone                          an index into zones
    en, own, ascii                strings: the English name; GeoNames' own name, where it is not the
                                  English one; its ASCII form, where it is neither; else empty
    zh-Hans, zh-Hant, ja          strings; zh-Hant empty where it is the same as zh-Hans
A name empty in Chinese or Japanese is one the place, region or country has none in: it is shown in
English. Places grouped by region, and fields rather than places one after the other, since like values
side by side compress best: about 0.8 MB, where the places most populous first and a row each took 1.1.
"""

import argparse
import ctypes
import io
import os
import struct
import sys
import zipfile
from collections import Counter, defaultdict
from ctypes import wintypes

LIMIT = 15000  # people
SEATS = {"PPLC", "PPLA", "PPLA2"}  # capitals, and seats of first- and second-level regions
GONE = {"PPLH", "PPLQ", "PPLW"}  # historical, abandoned and destroyed places
SIMPLIFIED_TAGS = ("zh-CN", "zh-Hans", "zh-SG")
TRADITIONAL_TAGS = ("zh-TW", "zh-Hant", "zh-HK", "zh-MO")
CHINESE_TAGS = ("zh",) + SIMPLIFIED_TAGS + TRADITIONAL_TAGS
LANGS = ("zh-Hans", "zh-Hant", "ja", "en")
CHINESE_COUNTRIES = ("CN", "TW", "HK", "MO")

HEADER = (
    "AnimeLogon places 1\n"
    "Places, their names, coordinates, populations, regions and time zones, from GeoNames\n"
    "(https://www.geonames.org/), licensed under CC BY 4.0 (https://creativecommons.org/licenses/by/4.0/).\n"
    "Selected, with names chosen and corrected, by tools/places/places.py in the AnimeLogon repository.\n"
)

# Names found wrong, by GeoNames id: what the place, region or country is called in the languages given.
# The comment says which it is and what GeoNames gave.
CORRECTIONS = {
    # China: names GeoNames gives wrong (the name of a subdistrict, a historical name, a misprint) ...
    1785623: {"zh-Hans": "昆山", "zh-Hant": "崑山"},  # Kunshan: 「玉山」, 「崑山」 as Simplified
    1798425: {"zh-Hans": "浦江"},  # Pujiang: 「浦阳」, the subdistrict its offices are in
    1809061: {"zh-Hans": "椒江"},  # Jiaojiang: 「椒江村」
    1789262: {"zh-Hans": "新沂"},  # Xinyi, Jiangsu: 「新安」, a town of it
    1815482: {"zh-Hans": "昌邑"},  # Changyi: 「奎聚」, a subdistrict of it
    1783988: {"zh-Hans": "诸城"},  # Zhucheng: 「密州」, its historical name
    9931406: {"zh-Hans": "建水"},  # Jianshui: 「碱水」
    1909733: {"zh-Hans": "巴南"},  # Banan: 「龙洲湾」, a subdistrict of it
    2033574: {"zh-Hans": "宣化"},  # Xuanhua: 「张家口市宣化区」
    1796989: {"zh-Hans": "开平"},  # Changsha, the seat of Kaiping: 「长沙」, the subdistrict
    1818673: {"zh-Hans": "大埔", "zh-Hant": "大埔"},  # Tai Po: 「大埔墟」, its market
    8400694: {"zh-Hant": "台州"},  # Taizhou, Zhejiang: 「臺州」 by conversion
    1786546: {"zh-Hans": "钟祥", "zh-Hant": "鍾祥"},  # Zhongxiang: none; 「鐘祥」 by conversion
    2036502: {"zh-Hans": "吉林市", "zh-Hant": "吉林市", "ja": "吉林市"},  # Jilin City, not the province
    1678008: {"ja": "金城"},  # Jincheng, Kinmen: 「晋城」, a city of Shanxi
    # ... and names it has none for, of China's largest places.
    13308620: {"zh-Hans": "宝安"},  # Bao'an
    1800480: {"zh-Hans": "闵行"},  # Minhang
    1816917: {"zh-Hans": "宝山"},  # Baoshan, Shanghai
    1794035: {"zh-Hans": "松江"},  # Songjiang
    1806508: {"zh-Hans": "嘉定"},  # Jiading
    7283386: {"zh-Hans": "常熟"},  # Changshu
    1806602: {"zh-Hans": "慈溪"},  # Cixi
    1797798: {"zh-Hans": "青浦"},  # Qingpu
    1798439: {"zh-Hans": "普陀"},  # Putuo, Shanghai
    1787375: {"zh-Hans": "杨浦"},  # Yangpu
    13405906: {"zh-Hans": "罗湖"},  # Luohu
    1787957: {"zh-Hans": "徐汇"},  # Xuhui
    1791351: {"zh-Hans": "武昌"},  # Wuchang
    1786455: {"zh-Hans": "沂水"},  # Yishui
    7602670: {"zh-Hans": "诸城"},  # Zhu Cheng City
    1789176: {"zh-Hans": "肥城"},  # Feicheng
    1805701: {"zh-Hans": "静安"},  # Jing'an
    1804586: {"zh-Hans": "莱阳"},  # Laiyang
    1813206: {"zh-Hans": "大冶"},  # Daye
    1785412: {"zh-Hans": "闸北"},  # Zhabei
    1793703: {"zh-Hans": "太仓"},  # Taicang
    1784055: {"zh-Hans": "庄河"},  # Zhuanghe
    2050971: {"zh-Hans": "青山"},  # Qingshan, Baotou
    2050970: {"zh-Hans": "昆都仑"},  # Hondlon (Kundulun), Baotou
    1815611: {"zh-Hans": "长宁"},  # Changning, Shanghai
    1808090: {"zh-Hans": "虹口"},  # Hongkou
    2036075: {"zh-Hans": "凌源"},  # Lingyuan
    1800519: {"zh-Hans": "明光"},  # Mingguang
    2035513: {"zh-Hans": "盘山"},  # Panshan
    1806096: {"zh-Hans": "胶州"},  # Jiaozhou
    1812256: {"zh-Hans": "东胜"},  # Dongsheng
    2033675: {"zh-Hans": "新民"},  # Xinmin
    1794140: {"zh-Hans": "泗水"},  # Sishui
    1786060: {"zh-Hans": "原平"},  # Yuanping
    12492662: {"zh-Hans": "绵竹", "en": "Mianzhu"},  # "Mianzhu, Deyang, Sichuan"
    2037643: {"zh-Hans": "东河"},  # Donghe, Baotou
    1785462: {"zh-Hans": "枣阳"},  # Zaoyang
    13527052: {"zh-Hans": "城关"},  # Chengguan, Lhasa
    1808106: {"zh-Hans": "洪江"},  # Hongjiang
    1794794: {"zh-Hans": "寿光"},  # Shouguang
    1792260: {"zh-Hans": "瓦房店"},  # Wafangdian
    1784818: {"zh-Hans": "永济"},  # Yongji, Shanxi
    1816858: {"zh-Hans": "八所"},  # Basuo
    2038365: {"zh-Hans": "北安"},  # Bei'an
    1809152: {"zh-Hans": "固原"},  # Guyuan, Ningxia
    1801455: {"zh-Hans": "枝江"},  # Zhijiang, Hubei
    1808981: {"zh-Hans": "韩城"},  # Hancheng
    2036106: {"zh-Hans": "辽中"},  # Liaozhong
    1810458: {"zh-Hans": "高密"},  # Gaomi
    1787031: {"zh-Hans": "兖州"},  # Yanzhou, Shandong
    1798632: {"zh-Hans": "平阴"},  # Pingyin
    1814544: {"zh-Hans": "大场"},  # Dachang, Shanghai
    7304020: {"zh-Hans": "凤凰"},  # Fenghuang
    1817990: {"zh-Hans": "安丘"},  # Anqiu
    1799823: {"zh-Hans": "南桥"},  # Nanqiao
    1798900: {"zh-Hans": "彭泽"},  # Pengze
    12277239: {"zh-Hans": "云龙"},  # Yunlong, Xuzhou
    1785716: {"zh-Hans": "邳州"},  # Pizhou
    1794479: {"zh-Hans": "莱西"},  # Laixi
    1803364: {"zh-Hans": "临朐"},  # Linqu
    1931681: {"zh-Hans": "维多利亚城", "zh-Hant": "維多利亞城"},  # Victoria, Hong Kong
    1818506: {"zh-Hans": "将军澳", "zh-Hant": "將軍澳"},  # Tseung Kwan O
    1819873: {"zh-Hans": "粉岭", "zh-Hant": "粉嶺"},  # Fanling
    11101593: {"zh-Hans": "东涌", "zh-Hant": "東涌"},  # Tung Chung
    1819091: {"zh-Hans": "薄扶林", "zh-Hant": "薄扶林"},  # Pok Fu Lam
    # Hong Kong's districts, which GeoNames names without the word for one or in Japanese not at all.
    7533598: {"zh-Hans": "中西区", "zh-Hant": "中西區", "ja": "中西区"},  # Central and Western
    7533608: {"zh-Hans": "东区", "zh-Hant": "東區", "ja": "東区"},  # Eastern
    7533609: {"zh-Hans": "南区", "zh-Hant": "南區", "ja": "南区"},  # Southern
    7533611: {"zh-Hans": "深水埗区", "zh-Hant": "深水埗區", "ja": "深水埗区"},  # Sham Shui Po
    7533613: {"zh-Hans": "黄大仙区", "zh-Hant": "黃大仙區", "ja": "黄大仙区"},  # Wong Tai Sin
    1819049: {"zh-Hans": "西贡区", "zh-Hant": "西貢區", "ja": "西貢区"},  # Sai Kung
    1818672: {"zh-Hans": "大埔区", "zh-Hant": "大埔區", "ja": "大埔区"},  # Tai Po
    1818458: {"zh-Hans": "荃湾区", "zh-Hant": "荃灣區", "ja": "荃湾区"},  # Tsuen Wan
    1818224: {"zh-Hans": "元朗区", "zh-Hant": "元朗區", "ja": "元朗区"},  # Yuen Long
    1819708: {"zh-Hans": "离岛区", "zh-Hant": "離島區", "ja": "離島区"},  # Islands
    7533617: {"zh-Hans": "北区", "zh-Hant": "北區", "ja": "北区"},  # North
    # Japan.
    6940394: {"zh-Hans": "埼玉", "zh-Hant": "埼玉"},  # Saitama: written in kana alone
    1855431: {"zh-Hans": "新潟", "zh-Hant": "新潟"},  # Niigata: 「新泻」 by conversion
    1855429: {"zh-Hans": "新潟县", "zh-Hant": "新潟縣"},  # Niigata Prefecture: 「新泻县」 by conversion
    1864518: {"zh-Hans": "调布", "zh-Hant": "調布", "ja": "調布"},  # Chōfu: 「調布ヶ丘」, a part of it
    1835841: {"ja": "韓国"},  # South Korea: 「大韓民国」
    # The world's largest cities, which GeoNames names in Simplified Chinese as Taiwan does or wrong.
    745044: {"zh-Hans": "伊斯坦布尔", "zh-Hant": "伊斯坦堡"},  # Istanbul
    2332459: {"zh-Hans": "拉各斯", "zh-Hant": "拉哥斯"},  # Lagos
    2314302: {"zh-Hans": "金沙萨", "zh-Hant": "金夏沙"},  # Kinshasa
    1566083: {"zh-Hans": "胡志明市", "zh-Hant": "胡志明市"},  # Ho Chi Minh City: 「胡志明」 alone is the man
    361058: {"zh-Hans": "亚历山大", "zh-Hant": "亞歷山卓"},  # Alexandria
    292223: {"zh-Hans": "迪拜", "zh-Hant": "杜拜"},  # Dubai
    108410: {"zh-Hans": "利雅得", "zh-Hant": "利雅德"},  # Riyadh
    1279233: {"zh-Hans": "艾哈迈达巴德", "zh-Hant": "艾哈邁達巴德"},  # Ahmedabad
    909137: {"zh-Hans": "卢萨卡", "zh-Hant": "路沙卡"},  # Lusaka
    53654: {"zh-Hans": "摩加迪沙", "zh-Hant": "摩加迪休"},  # Mogadishu
    202061: {"zh-Hans": "基加利", "zh-Hant": "吉佳利"},  # Kigali
    5391811: {"zh-Hans": "圣迭戈", "zh-Hant": "聖地牙哥"},  # San Diego
    3441575: {"zh-Hans": "蒙得维的亚", "zh-Hant": "蒙特維多"},  # Montevideo
    616052: {"zh-Hans": "埃里温", "zh-Hant": "葉里溫"},  # Yerevan
    95446: {"zh-Hans": "埃尔比勒", "zh-Hant": "埃爾比勒", "ja": "アルビール"},  # Erbil: the province's name
    2193733: {"zh-Hans": "奥克兰", "zh-Hant": "奧克蘭"},  # Auckland: 「奥克兰都会」
    360995: {"zh-Hans": "吉萨", "zh-Hant": "吉薩"},  # Giza: none
    1179400: {"zh-Hans": "费萨拉巴德", "zh-Hant": "費薩拉巴德"},  # Faisalabad: none
    1267995: {"zh-Hans": "坎普尔", "zh-Hant": "坎普爾"},  # Kanpur: none
    5133273: {"zh-Hans": "皇后区", "zh-Hant": "皇后區", "ja": "クイーンズ"},  # Queens: none
    5110266: {"zh-Hans": "布朗克斯", "zh-Hant": "布朗克斯", "ja": "ブロンクス"},  # The Bronx: none
    1526273: {"zh-Hans": "阿斯塔纳", "zh-Hant": "阿斯塔納", "ja": "アスタナ"},  # Astana: none
    1622786: {"zh-Hans": "望加锡", "zh-Hant": "望加錫"},  # Makassar: none
    5125771: {"ja": "マンハッタン"},  # Manhattan
    # States of the United States named in Simplified Chinese as Taiwan names them.
    4736286: {"zh-Hans": "得克萨斯州", "zh-Hant": "德克薩斯州"},  # Texas
    6254928: {"zh-Hans": "弗吉尼亚州", "zh-Hant": "維吉尼亞州"},  # Virginia
    4826850: {"zh-Hans": "西弗吉尼亚州", "zh-Hant": "西維吉尼亞州"},  # West Virginia
    4896861: {"zh-Hans": "伊利诺伊州", "zh-Hant": "伊利諾州"},  # Illinois
    4482348: {"zh-Hans": "北卡罗来纳州", "zh-Hant": "北卡羅萊納州"},  # North Carolina
    4597040: {"zh-Hans": "南卡罗来纳州", "zh-Hant": "南卡羅萊納州"},  # South Carolina
    6254926: {"zh-Hans": "马萨诸塞州", "zh-Hant": "麻薩諸塞州"},  # Massachusetts: 「麻省」
    5879092: {"zh-Hans": "阿拉斯加州", "zh-Hant": "阿拉斯加州"},  # Alaska
}


# --- Windows --------------------------------------------------------------------------------------

kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
kernel32.LCMapStringEx.argtypes = [wintypes.LPCWSTR, wintypes.DWORD, wintypes.LPCWSTR, ctypes.c_int, wintypes.LPWSTR,
                                   ctypes.c_int, ctypes.c_void_p, ctypes.c_void_p, wintypes.LPARAM]
kernel32.LCMapStringEx.restype = ctypes.c_int
LCMAP_SIMPLIFIED_CHINESE = 0x02000000
LCMAP_TRADITIONAL_CHINESE = 0x04000000


def lcmap(text, locale, flags):
    n = kernel32.LCMapStringEx(locale, flags, text, -1, None, 0, None, None, 0)
    if n <= 0:
        raise OSError(ctypes.get_last_error(), "LCMapStringEx")
    out = ctypes.create_unicode_buffer(n)
    kernel32.LCMapStringEx(locale, flags, text, -1, out, n, None, None, 0)
    return out.value


_simplified, _traditional = {}, {}


def simplified(text):
    if text not in _simplified:
        _simplified[text] = lcmap(text, "zh-CN", LCMAP_SIMPLIFIED_CHINESE)
    return _simplified[text]


def traditional(text):
    if text not in _traditional:
        _traditional[text] = lcmap(text, "zh-TW", LCMAP_TRADITIONAL_CHINESE)
    return _traditional[text]


cabinet = ctypes.WinDLL(os.path.join(os.environ["SystemRoot"], "System32", "cabinet.dll"), use_last_error=True)
COMPRESS_ALGORITHM_LZMS = 5
for _name in ("CreateCompressor", "CreateDecompressor"):
    getattr(cabinet, _name).argtypes = [wintypes.DWORD, ctypes.c_void_p, ctypes.POINTER(ctypes.c_void_p)]
    getattr(cabinet, _name).restype = wintypes.BOOL
for _name in ("Compress", "Decompress"):
    getattr(cabinet, _name).argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_size_t,
                                        ctypes.POINTER(ctypes.c_size_t)]
    getattr(cabinet, _name).restype = wintypes.BOOL
for _name in ("CloseCompressor", "CloseDecompressor"):
    getattr(cabinet, _name).argtypes = [ctypes.c_void_p]


def lzms(data, compress):
    """`data` compressed with LZMS in the Compression API's buffer mode, or decompressed from it."""
    handle = ctypes.c_void_p()
    if not (cabinet.CreateCompressor if compress else cabinet.CreateDecompressor)(COMPRESS_ALGORITHM_LZMS, None, ctypes.byref(handle)):
        raise OSError(ctypes.get_last_error(), "CreateCompressor")
    try:
        run = cabinet.Compress if compress else cabinet.Decompress
        size = ctypes.c_size_t(0)
        run(handle, data, len(data), None, 0, ctypes.byref(size))  # asks how much room it needs
        out = ctypes.create_string_buffer(size.value)
        if not run(handle, data, len(data), out, size.value, ctypes.byref(size)):
            raise OSError(ctypes.get_last_error(), "Compress" if compress else "Decompress")
        return out.raw[:size.value]
    finally:
        (cabinet.CloseCompressor if compress else cabinet.CloseDecompressor)(handle)


# --- names ----------------------------------------------------------------------------------------

def is_hanzi(c):
    o = ord(c)
    return 0x3400 <= o <= 0x9FFF or 0xF900 <= o <= 0xFAFF or 0x20000 <= o <= 0x3FFFF


def is_chinese(name):
    """Chinese characters alone, and the middle dot of transliterated names."""
    return bool(name) and all(is_hanzi(c) or c == "·" for c in name)


def is_kana(c, katakana=True, hiragana=True):
    return (katakana and 0x30A0 <= ord(c) <= 0x30FF) or (hiragana and 0x3040 <= ord(c) <= 0x309F)


def is_japanese(name):
    """Written in Japanese: kanji and kana, not a romanization."""
    return bool(name) and all(is_hanzi(c) or is_kana(c) or c in "々·" for c in name)


def is_reading(name):
    """In hiragana alone: how a name is read (おおさかし), rather than how it is written."""
    return all(is_kana(c, katakana=False) for c in name)


def is_mixed(name):
    """Kanji and katakana in one word: how Japanese writes a Chinese place whose character it lacks
    (「イ坊」 for 濰坊), which the Traditional name shows better."""
    return any(is_hanzi(c) for c in name) and any(is_kana(c, hiragana=False) for c in name)


def city_name(name):
    """A city's or a district's name without 「市」 or 「区」 (「特別市」, 「新区」), as long as two
    characters are left."""
    for suffix in ("特別市", "特别市", "広域市", "廣域市", "广域市", "市", "新区", "新區", "区", "區"):
        if name.endswith(suffix) and len(name) - len(suffix) >= 2:
            return name[:-len(suffix)]
    return name


# Kanji Japanese simplified after 1946 (shinjitai) that Chinese writes in their older form, as Traditional
# Chinese still does: a Japanese place's name in Chinese characters is its kanji with these put back, then
# converted to Simplified as any Traditional name is (「浜松」 is 「濱松」, 「滨松」).
SHINJITAI = dict(zip(
    "広沢戸黒渋豊栄浜斎竜恵徳県塩鉄関駅桜亀歳稲姫郷薬鶏渓荘営単来剣伝転円発隣将巣処滝辺児帯舘静摂歩毎礼穂縄縁総蔵覚観読"
    "軽鉱険雑霊黄麦齢弥湾満焼経続脳芸衛誉賛遅酔釈銭録鎮隠顕駆騒験亜圧囲医応欧奥横温穏仮価画会壊懐絵学楽巻気帰峡狭暁区"
    "蛍継撃圏検権厳効恒号国済参残歯実写寿収従縦称乗浄譲触寝晋真尽図瀬声斉専浅戦禅双壮争増属対体団断昼庁灯当党独廃売仏"
    "変宝万与様頼乱覧両緑歴恋労楼",
    "廣澤戶黑澀豐榮濱齋龍惠德縣鹽鐵關驛櫻龜歲稻姬鄉藥雞溪莊營單來劍傳轉圓發鄰將巢處瀧邊兒帶館靜攝步每禮穗繩緣總藏覺觀讀"
    "輕鑛險雜靈黃麥齡彌灣滿燒經續腦藝衞譽贊遲醉釋錢錄鎭隱顯驅騷驗亞壓圍醫應歐奧橫溫穩假價畫會壞懷繪學樂卷氣歸峽狹曉區"
    "螢繼擊圈檢權嚴效恆號國濟參殘齒實寫壽收從縱稱乘淨讓觸寢晉眞盡圖瀨聲齊專淺戰禪雙壯爭增屬對體團斷晝廳燈當黨獨廢賣佛"
    "變寶萬與樣賴亂覽兩綠歷戀勞樓"))
assert len(SHINJITAI) == 183


def from_japanese(name):
    """(Simplified, Traditional) for a Japanese place's name in kanji alone, or empty ones."""
    if not name or not all(is_hanzi(c) for c in name):
        return "", ""
    hant = "".join(SHINJITAI.get(c, c) for c in name)
    return simplified(hant), hant


PART_SUFFIXES = ("街道", "镇", "鎮", "乡", "鄉", "村", "路")

CN_REGION_SUFFIXES = ("维吾尔自治区", "維吾爾自治區", "壮族自治区", "壯族自治區", "回族自治区", "回族自治區", "自治区", "自治區",
                      "特别行政区", "特別行政區", "省", "市")


def cn_region_name(name):
    """A region of China's name without the suffix of its kind: 「浙江」, 「天津」, 「西藏」."""
    for suffix in CN_REGION_SUFFIXES:
        if name.endswith(suffix) and len(name) - len(suffix) >= 2:
            return name[:-len(suffix)]
    return name


def as_is(name):
    return name


class Alt:
    """One of GeoNames' alternate names."""
    __slots__ = ("tag", "name", "preferred", "short", "colloquial", "historic", "order")

    def __init__(self, fields, order):
        self.tag, self.name = fields[2], fields[3]
        self.preferred, self.short = fields[4] == "1", fields[5] == "1"
        self.colloquial, self.historic = fields[6] == "1", fields[7] == "1"
        self.order = order


def chinese_names(alts, shorten):
    """(Simplified, Traditional) for a place, region or country with these alternate names; empty where
    it has no Chinese name. `shorten` takes a name to the form shown (city_name, cn_region_name)."""
    names = [a for a in alts if a.tag in CHINESE_TAGS and not a.historic and not a.colloquial and is_chinese(a.name)]
    # A subdistrict's, town's, village's or street's name (「澄江街道」 for Jiangyin) is a part of the place
    # GeoNames put its point in, not the place: one of its other names, where it has any, is.
    whole = [a for a in names if not a.name.endswith(PART_SUFFIXES)]
    names = whole or names
    if not names:
        return "", ""
    key = lambda name: shorten(simplified(name))
    votes = Counter()
    for a in names:
        votes[key(a.name)] += 2 if a.preferred else 1
        # Written as a city (「江阴市」), it is the city's name, where another may be a district's.
        if shorten is city_name and a.name.endswith("市"):
            votes[key(a.name)] += 1
    for a in alts:
        if a.tag == "ja" and not a.historic and is_chinese(a.name) and key(a.name) in votes:
            votes[key(a.name)] += 1
    first = {}
    for a in names:
        first.setdefault(key(a.name), a.order)
    # Of names with as many votes, the shorter (「奉贤」 rather than 「奉贤区」), then the one listed first.
    best = max(votes, key=lambda k: (votes[k], -len(k), -first[k]))
    chosen = [a for a in names if key(a.name) == best]

    def pick(tags, written):
        fits = [a for a in chosen if written(a.name)]
        fits.sort(key=lambda a: (a.tag not in tags, a.tag != "zh", not a.preferred, len(a.name), a.order))
        return fits[0].name if fits else ""

    hans = pick(SIMPLIFIED_TAGS, lambda n: simplified(n) == n)
    hant = pick(TRADITIONAL_TAGS, lambda n: traditional(n) == n)
    hans = shorten(hans) if hans else shorten(simplified(hant or chosen[0].name))
    hant = shorten(hant) if hant else shorten(to_traditional(hans))
    return hans, hant


def to_traditional(name):
    """A Simplified name in Traditional, by Windows' conversion, which leaves 「云」 alone since it is both
    a character of its own and the simplified 「雲」: in a place's name it is nearly always 「雲」
    (「雲南」, 「連雲港」)."""
    return traditional(name).replace("云", "雲")


def japanese_name(alts, shorten, chinese_place):
    """A place's Japanese name. Of a place in China, Taiwan, Hong Kong or Macao, a name half in katakana
    is passed over (its Traditional name serves instead, build())."""
    names = [a for a in alts if a.tag == "ja" and not a.historic and not a.colloquial and is_japanese(a.name)]
    # A short name is shown as it is: 「四日市」 is short for 「四日市市」 and keeps its 「市」.
    shown = lambda a: a.name if a.short else shorten(a.name)
    if chinese_place:
        names = [a for a in names if not is_mixed(shown(a))]
    if not names:
        return ""
    # The short name first, unless it is a single character (「北」 for 「北区」).
    names.sort(key=lambda a: (not (a.short and len(a.name) > 1), not a.preferred, is_reading(a.name), a.order))
    return shown(names[0])


def english_name(alts, own):
    names = [a for a in alts if a.tag == "en" and a.preferred and not a.historic and not a.colloquial and a.name.strip()]
    names.sort(key=lambda a: a.order)
    return names[0].name if names else own


# --- reading GeoNames -----------------------------------------------------------------------------

def read(folder):
    places = {}
    with zipfile.ZipFile(os.path.join(folder, "cities5000.zip")) as z, z.open("cities5000.txt") as f:
        for line in io.TextIOWrapper(f, encoding="utf-8"):
            c = line.rstrip("\n").split("\t")
            pop, code = int(c[14] or 0), c[7]
            if (pop >= LIMIT or code in SEATS) and code not in GONE:
                places[int(c[0])] = dict(own=c[1], ascii=c[2], lat=float(c[4]), lon=float(c[5]), code=code, cc=c[8],
                                         a1=c[10], pop=pop, tz=c[17])
    regions = {}  # "CN.04" -> {id, en}
    with open(os.path.join(folder, "admin1CodesASCII.txt"), encoding="utf-8") as f:
        for line in f:
            code, name, _, gid = line.rstrip("\n").split("\t")
            regions[code] = dict(id=int(gid), en=name)
    countries = {}  # "CN" -> {id, en}
    with open(os.path.join(folder, "countryInfo.txt"), encoding="utf-8") as f:
        for line in f:
            if line.startswith("#"):
                continue
            c = line.rstrip("\n").split("\t")
            countries[c[0]] = dict(id=int(c[16]) if c[16] else 0, en=c[4])
    wanted = set(places) | {r["id"] for r in regions.values()} | {c["id"] for c in countries.values() if c["id"]}
    alts = defaultdict(list)
    tags = set(CHINESE_TAGS) | {"ja", "en"}
    order = 0
    with zipfile.ZipFile(os.path.join(folder, "alternateNamesV2.zip")) as z, z.open("alternateNamesV2.txt") as f:
        for line in io.TextIOWrapper(f, encoding="utf-8"):
            c = line.rstrip("\n").split("\t")
            if len(c) > 7 and c[2] in tags and int(c[1]) in wanted:
                alts[int(c[1])].append(Alt(c, order))
                order += 1
    return places, regions, countries, alts


# --- writing --------------------------------------------------------------------------------------

def number(n):
    assert n >= 0
    out = bytearray()
    while True:
        b = n & 0x7F
        n >>= 7
        out.append(b | (0x80 if n else 0))
        if not n:
            return bytes(out)


def signed(n):
    return number(n * 2 if n >= 0 else -n * 2 - 1)


def string(text):
    data = text.encode("utf-8")
    assert b"\0" not in data
    return data + b"\0"


def build(places, regions, countries, alts):
    stats = Counter()

    def names_of(gid, en, shorten, country=""):
        chinese_place = country in CHINESE_COUNTRIES
        hans, hant = chinese_names(alts.get(gid, []), shorten)
        names = {"zh-Hans": hans, "zh-Hant": hant, "ja": japanese_name(alts.get(gid, []), shorten, chinese_place and shorten is city_name), "en": en}
        # Chinese writes the places of Japan and Korea in the characters Japanese writes them in: one
        # GeoNames has no Chinese name for is named by its Japanese one, and a Traditional name made by
        # conversion gives way to the Japanese one's (「岩手縣」, not 「巖手縣」).
        if country in ("JP", "KR"):
            hans, hant = from_japanese(names["ja"])
            if not names["zh-Hans"]:
                names["zh-Hans"], names["zh-Hant"] = hans, hant
                stats["zh-from-ja"] += bool(hans) and bool(shorten is city_name)
            elif hant and simplified(hant) == names["zh-Hans"] and not any(a.name == names["zh-Hant"] for a in alts.get(gid, [])):
                names["zh-Hant"] = hant
        fixed = CORRECTIONS.get(gid, {})
        names.update(fixed)
        # A Simplified name corrected alone takes its Traditional name with it, unless the one there is
        # already the same name.
        if "zh-Hans" in fixed and "zh-Hant" not in fixed and (not names["zh-Hant"] or simplified(names["zh-Hant"]) != fixed["zh-Hans"]):
            names["zh-Hant"] = to_traditional(fixed["zh-Hans"])
        # Japanese writes the places of China, Taiwan, Hong Kong and Macao in kanji: one GeoNames has no
        # Japanese name for is closer in its Traditional name than in English.
        if chinese_place and not names["ja"]:
            names["ja"] = names["zh-Hant"]
            stats["ja-from-zh-Hant"] += bool(names["ja"])
        return names

    # A place's region: its first-level region where GeoNames knows it, else its country's "no region".
    region_of = lambda p: p["cc"] + "." + p["a1"] if p["cc"] + "." + p["a1"] in regions else p["cc"] + "."
    ids = sorted(places, key=lambda i: (places[i]["cc"], region_of(places[i]), -places[i]["pop"], i))
    zones = sorted({places[i]["tz"] for i in ids})
    used_countries = sorted({places[i]["cc"] for i in ids})
    used_regions = sorted({region_of(places[i]) for i in ids})
    zone_at = {z: n for n, z in enumerate(zones)}
    country_at = {c: n for n, c in enumerate(used_countries)}

    out = bytearray(b"ALPL" + number(1) + number(len(zones)) + number(len(used_countries)) + number(len(used_regions)) + number(len(ids)))
    for z in zones:
        out += string(z)
    country_names = {}
    for cc in used_countries:
        c = countries.get(cc, dict(id=0, en=cc))
        n = country_names[cc] = names_of(c["id"], c["en"], as_is)
        out += string(cc) + b"".join(string(n[lang]) for lang in LANGS)
    count = Counter(region_of(places[i]) for i in ids)
    for code in used_regions:
        out += number(country_at[code.split(".")[0]]) + number(count[code])
    region_names = {}
    for code in used_regions:
        cc, own = code.split(".")
        if own:
            r = regions[code]
            n = region_names[code] = names_of(r["id"], r["en"], cn_region_name if cc == "CN" else as_is, cc)
        else:
            n = dict.fromkeys(LANGS, "")
        out += b"".join(string(n[lang]) for lang in LANGS)

    rows = []
    for i in ids:
        p = places[i]
        n = names_of(i, english_name(alts.get(i, []), p["own"]), city_name, p["cc"])
        own = p["own"] if p["own"] != n["en"] else ""
        ascii_ = p["ascii"] if p["ascii"] not in (n["en"], p["own"]) else ""
        rows.append((i, p, n, own, ascii_))
        for lang in ("zh-Hans", "zh-Hant", "ja"):
            stats[lang] += bool(n[lang])
        stats["china"] += p["cc"] == "CN"
        stats["china-zh-Hans"] += p["cc"] == "CN" and bool(n["zh-Hans"])
    lat = lon = 0
    for _, p, _, _, _ in rows:
        out += signed(round(p["lat"] * 1e4) - lat) + signed(round(p["lon"] * 1e4) - lon)
        lat, lon = round(p["lat"] * 1e4), round(p["lon"] * 1e4)
    before = None
    for _, p, _, _, _ in rows:
        same = before is not None and region_of(before) == region_of(p)
        out += number(before["pop"] - p["pop"] if same else p["pop"])
        before = p
    for _, p, _, _, _ in rows:
        out += number(zone_at[p["tz"]])
    for field in (lambda r: r[2]["en"], lambda r: r[3], lambda r: r[4], lambda r: r[2]["zh-Hans"],
                  lambda r: "" if r[2]["zh-Hant"] == r[2]["zh-Hans"] else r[2]["zh-Hant"], lambda r: r[2]["ja"]):
        out += b"".join(string(field(r)) for r in rows)

    stats["places"] = len(rows)
    stats["zones"], stats["countries"] = len(zones), len(used_countries)
    stats["regions"] = len(region_names)
    for lang in ("zh-Hans", "zh-Hant", "ja"):
        stats["regions-" + lang] = sum(bool(n[lang]) for n in region_names.values())
        stats["countries-" + lang] = sum(bool(n[lang]) for n in country_names.values())
    return bytes(out), rows, region_names, country_names, stats


def review(path, rows, region_names, country_names, alts):
    """The largest places of China, Japan, Taiwan, Hong Kong and Macao, and of the world, with the names
    chosen and every name GeoNames has for them; then the regions of a few countries, and every country."""
    picked, seen = [], set()
    largest = sorted(rows, key=lambda r: -r[1]["pop"])
    for cc, count in (("CN", 400), ("JP", 150), ("TW", 60), ("HK", 30), ("MO", 10), (None, 500)):
        n = 0
        for row in largest:
            if (cc is None or row[1]["cc"] == cc) and n < count:
                n += 1
                if row[0] not in seen:
                    seen.add(row[0])
                    picked.append(row)
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write("id\tcountry\tregion\tpopulation\ten\town\tascii\tzh-Hans\tzh-Hant\tja\tGeoNames\n")
        for gid, p, n, own, ascii_ in picked:
            region = region_names.get(p["cc"] + "." + p["a1"], {}).get("zh-Hans", "")
            raw = " | ".join(f"{a.tag}:{a.name}{'*' if a.preferred else ''}{'~' if a.short else ''}{'!' if a.historic else ''}"
                             for a in alts.get(gid, []) if a.tag != "en")
            f.write(f"{gid}\t{p['cc']}\t{region}\t{p['pop']}\t{n['en']}\t{own}\t{ascii_}\t{n['zh-Hans']}\t{n['zh-Hant']}\t{n['ja']}\t{raw}\n")
        f.write("\nregions\n")
        for code, n in sorted(region_names.items()):
            if code.split(".")[0] in ("CN", "JP", "TW", "HK", "MO", "US", "KR", "GB"):
                f.write(f"{code}\t{n['en']}\t{n['zh-Hans']}\t{n['zh-Hant']}\t{n['ja']}\n")
        f.write("\ncountries\n")
        for cc, n in sorted(country_names.items()):
            f.write(f"{cc}\t{n['en']}\t{n['zh-Hans']}\t{n['zh-Hant']}\t{n['ja']}\n")


def main():
    sys.stdout.reconfigure(encoding="utf-8")
    here = os.path.dirname(os.path.abspath(__file__))
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("folder", help="the folder with the four GeoNames files")
    ap.add_argument("--out", default=os.path.join(here, "..", "..", "res", "places", "places.bin"))
    ap.add_argument("--review", help="where to write the names chosen for the largest places")
    args = ap.parse_args()

    places, regions, countries, alts = read(args.folder)
    data, rows, region_names, country_names, stats = build(places, regions, countries, alts)
    packed = lzms(data, True)
    assert lzms(packed, False) == data
    with open(args.out, "wb") as f:
        f.write(HEADER.encode("ascii") + b"\0" + struct.pack("<I", len(data)) + packed)
    if args.review:
        review(args.review, rows, region_names, country_names, alts)

    n = stats["places"]
    share = lambda k, total: f"{stats[k]} ({stats[k] * 100 / total:.1f} %)"
    print(f"{n} places, {stats['countries']} countries, {stats['regions']} regions, {stats['zones']} time zones")
    print(f"data {len(data):,} bytes, compressed {len(packed):,}; the file {os.path.getsize(args.out):,} bytes")
    print(f"places named in Simplified Chinese {share('zh-Hans', n)} ({stats['zh-from-ja']} of them from Japanese), Traditional {share('zh-Hant', n)}, "
          f"Japanese {share('ja', n)} ({stats['ja-from-zh-Hant']} of them from Traditional Chinese), English {n} (100 %); "
          f"in China, in Chinese {share('china-zh-Hans', stats['china'])}")
    for what in ("regions", "countries"):
        total = stats[what]
        print(f"{what} named in Simplified Chinese {share(what + '-zh-Hans', total)}, Traditional {share(what + '-zh-Hant', total)}, "
              f"Japanese {share(what + '-ja', total)}")


if __name__ == "__main__":
    main()
