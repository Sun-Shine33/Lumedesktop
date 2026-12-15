"""Generate matching WebView search names and native weather coordinates."""

import argparse
from collections import Counter
import hashlib
import json
from pathlib import Path
import re
import zipfile


ROOT = Path(__file__).resolve().parents[1]
FEATURES = {"ADM1", "ADM2", "ADM3", "PPLC", "PPLA", "PPLA2"}
CITY_FEATURES = {"PPLC", "PPLA", "PPLA2"}
REGIONAL_FEATURES = {"TW": {"ADM2", "ADM3"}, "HK": {"ADM1", "PPLC"}, "MO": {"ADM1", "PPLC"}}
MAX_ARCHIVE_BYTES = 64 * 1024 * 1024
MAX_DATA_BYTES = 256 * 1024 * 1024
MAX_LOCATIONS = 8192
HAN_NAME = re.compile(r"[\u3400-\u9fff·]{2,36}")

# GeoNames uses FIPS codes for these mainland subdivisions.
PROVINCES = dict(zip(
    "01 02 03 04 05 06 07 08 09 10 11 12 13 14 15 16 18 19 20 21 22 23 24 25 26 28 29 30 31 32 33".split(),
    "安徽 浙江 江西 江苏 吉林 青海 福建 黑龙江 河南 河北 湖南 湖北 新疆 西藏 甘肃 广西 贵州 辽宁 内蒙古 宁夏 北京 上海 山西 山东 陕西 天津 云南 广东 海南 四川 重庆".split(),
))
TERRITORIES = {"TW": "台湾", "HK": "香港", "MO": "澳门"}
MUNICIPALITIES = {"22", "23", "28", "33"}
MUNICIPALITY_DIVISIONS = {"市辖区", "县", "市轄區", "縣"}
DIRECT_ADMIN_IDS = {
    1529194, 1790370, 1791540, 1791778, 1792374, 1792571, 1792925, 1795614,
    1797536, 1797544, 1798313, 1803461, 1803557, 1804250, 1805010, 1812824,
    1815226, 8079473, 8080717, 8080762, 12258642, 12324192, 12324193,
    12324194, 12324195, 12324196, 12324197, 12324198, 12324199, 12324200,
    12324201, 12324203, 12324205, 12324206, 12324207, 12324208, 12324209, 12324210,
}

# Character conversions used by the selected GeoNames Traditional Chinese
# aliases. Keeping this table here makes generated labels stable across hosts.
TRADITIONAL_TO_SIMPLIFIED = str.maketrans(dict(zip(
    "龍島興環鶯壢軍壇雲雙莊蘇鹽員樹楊馬貢愛羅頭魚館義圍寧獅庫車復橫鳳鑼裡麥廟聖蘭歸鳥來區樂鄉霧濱萬岡鎮灣學豐濃將銅崙營彌風門濟蓮恆達蘆頂巒裏滿東嶼橋壽離連間長臺園邊綠順龜縣瑪內觀線國華峽壯結寶腳棲勢烏關榮",
    "龙岛兴环莺坜军坛云双庄苏盐员树杨马贡爱罗头鱼馆义围宁狮库车复横凤锣里麦庙圣兰归鸟来区乐乡雾滨万冈镇湾学丰浓将铜仑营弥风门济莲恒达芦顶峦里满东屿桥寿离连间长台园边绿顺龟县玛内观线国华峡壮结宝脚栖势乌关荣"
)))

# A few city centers lack the ADM2 code. Use the corresponding GeoNames
# administrative-area ID from the same export so their mainland districts group.
CITY_CENTER_PARENTS = {
    1790645: "3502",  # 厦门
    1796669: "4112",  # 三门峡
    12446699: "2327",  # 大兴安岭
}
NAME_OVERRIDES = {
    # GeoNames has no Chinese alternate name for these records, so their
    # visible labels are supplied here instead of falling back to ASCII.
    1279813: "畹町镇",
    1279969: "索县",
    1529450: "和硕县",
    1529474: "和静县",
    1784840: "昭通地区",
    1788532: "信阳地区",
    1790730: "下关市",
    1796131: "商丘县",
    1796133: "商丘地区",
    1799613: "南阳县",
    1802268: "龙岩市",
    1803588: "临沧县",
    1803665: "丽江纳西族自治县",
    1806069: "椒江区",
    1808389: "衡水市",
    1815075: "郴县",
    1815759: "常德县",
    1815760: "常德市",
    1817964: "安顺县",
    1790585: "襄阳市",
    1796669: "三门峡市",
    1799614: "南阳市",
    8029389: "鹰手营子矿区",
    13527051: "林周县",
    13527052: "城关区",
    1665148: "新北市",  # The export also contains the historical Taipei County name.
    1667900: "桃园市",  # The export also contains the historical Taoyuan County name.
    1818224: "元朗区",
    1818458: "荃湾区",
    1818672: "大埔区",
    1819049: "西贡区",
    7533609: "南区",
    7533611: "深水埗区",
    7533613: "黄大仙区",
    7533614: "观塘区",
    1819729: "香港",
    1821274: "澳门",
    11875154: "花地玛堂区",
    11875155: "圣安多尼堂区",
    11875156: "望德堂区",
    11875157: "大堂区",
    11875158: "风顺堂区",
    11875159: "嘉模堂区",
    11875160: "路氹填海区",
    11875161: "圣方济各堂区",
    7576176: "鱼峰区",
    7576177: "城中区",
    7576180: "柳北区",
    7576952: "张桥镇",
    7576953: "郭猛镇",
    7601808: "毛集镇",
    7626688: "辉腾锡勒草原",
    7870611: "沙依巴克区",
    8617184: "阿拉善左旗",
    8617187: "额济纳旗",
    8617227: "阿拉善右旗",
    9972733: "康县",
    10301949: "东川区",
    11154474: "新邵县",
    11205514: "安州区",
    11288134: "景东彝族自治县",
    12746458: "西陵区",
    12746797: "中牟县",
    12746798: "洋浦经济开发区",
    12746883: "彭泽县",
    12746895: "寿王坟镇",
    12746897: "建三江",
    12746904: "张家港市",
    12908661: "富拉尔基区",
}


def simplified(text):
    return text.translate(TRADITIONAL_TO_SIMPLIFIED)


def names(row, place_id, country):
    aliases = [row[1], *row[3].split(",")]
    chinese = [(simplified(alias) if country != "CN" else alias)
               for alias in aliases if HAN_NAME.fullmatch(alias)]
    code = row[7]
    ascii_name = row[2].strip()[:100]
    if place_id in NAME_OVERRIDES:
        return NAME_OVERRIDES[place_id], ascii_name
    if country == "CN" and code == "ADM1":
        return PROVINCES[row[10]], ascii_name
    if country == "TW":
        if code == "ADM2":
            preferred = ("县", "市")
        else:
            preferred = ("自治县", "新区", "林区", "特区", "自治旗", "县", "区", "市", "旗")
    elif country in {"HK", "MO"}:
        preferred = ("区", "堂区", "市")
    else:
        preferred = ("自治县", "新区", "林区", "特区", "自治旗", "县", "区", "市", "旗") if code == "ADM3" else (
            "自治州", "地区", "市", "州", "盟")
    for ending in preferred:
        for alias in chinese:
            if alias.endswith(ending) and len(alias) > len(ending):
                return alias, ascii_name
    return (chinese[0] if chinese else row[1].strip()[:100]), ascii_name


def places(archive, country):
    if archive.stat().st_size > MAX_ARCHIVE_BYTES:
        raise ValueError(f"{country}.zip exceeds the compressed input limit")
    with zipfile.ZipFile(archive) as source:
        info = source.getinfo(f"{country}.txt")
        if info.file_size > MAX_DATA_BYTES:
            raise ValueError(f"{country}.txt exceeds the uncompressed input limit")
        with source.open(info) as lines:
            for encoded in lines:
                row = encoded.decode("utf-8").rstrip("\r\n").split("\t")
                if len(row) != 19:
                    raise ValueError(f"Invalid GeoNames {country} record width")
                if row[8] != country:
                    continue
                feature = row[7]
                if country == "CN":
                    if feature not in FEATURES or row[10] not in PROVINCES:
                        continue
                elif feature not in REGIONAL_FEATURES[country]:
                    continue
                place_id = int(row[0])
                latitude, longitude = float(row[4]), float(row[5])
                if not (0 < place_id < 2**32 and -90 <= latitude <= 90 and -180 <= longitude <= 180):
                    raise ValueError(f"Unexpected GeoNames ID or coordinates for {place_id}")
                if country == "CN" and not (0 < latitude <= 55 and 70 <= longitude <= 140):
                    raise ValueError(f"Unexpected mainland coordinates for {place_id}")
                name, latin_name = names(row, place_id, country)
                if (not HAN_NAME.fullmatch(name) or not latin_name or
                        any(ord(char) < 32 for char in name + latin_name)):
                    raise ValueError(f"Invalid name for {place_id}")
                yield (place_id, latitude, longitude, feature, country, row[10], row[11], name, latin_name)


def generate(archives, output_root, verify):
    entries = [place for country in ("CN", "TW", "HK", "MO")
               for place in places(archives[country], country)]
    if len(entries) > MAX_LOCATIONS:
        raise ValueError("Generated weather location catalog exceeds the native capacity")

    prefectures = {}
    direct_prefectures = set()
    capital_names = set()
    taiwan_cities = {}
    for place_id, _, _, feature, country, province, prefecture, name, _ in entries:
        if country == "CN":
            if feature == "ADM2" and prefecture:
                prefectures[province, prefecture] = name
                if place_id in DIRECT_ADMIN_IDS:
                    direct_prefectures.add((province, prefecture))
            if feature in CITY_FEATURES:
                prefecture = CITY_CENTER_PARENTS.get(place_id, prefecture)
                capital_names.add((province, prefecture, name.removesuffix("市")))
        elif country == "TW" and feature == "ADM2":
            if not prefecture or prefecture in taiwan_cities:
                raise ValueError(f"Missing or duplicate Taiwan city code for {place_id}")
            taiwan_cities[prefecture] = name

    counts = Counter()
    ui_rows = []
    native_rows = []
    seen = set()
    for place_id, latitude, longitude, feature, country, province, prefecture, name, latin_name in sorted(entries):
        if place_id in seen:
            raise ValueError(f"Duplicate GeoNames ID {place_id}")
        seen.add(place_id)
        if country == "CN":
            if (feature == "ADM2" and place_id not in DIRECT_ADMIN_IDS
                    and (province, prefecture, name.removesuffix("市")) in capital_names):
                continue
            if feature == "ADM1" and province in MUNICIPALITIES:
                continue
            if feature == "ADM2" and province in MUNICIPALITIES and name in MUNICIPALITY_DIVISIONS:
                continue
            display_province = PROVINCES[province]
            parent = prefectures.get((province, prefecture), "")
            level = "district"
            if feature == "ADM1":
                level, city = "province", ""
            elif province in MUNICIPALITIES:
                city = display_province
                if feature != "ADM3":
                    level = "city"
            elif place_id in DIRECT_ADMIN_IDS or (province, prefecture) in direct_prefectures:
                city = "省直辖"
            elif feature == "ADM2":
                level, city = "city", name
            elif feature in CITY_FEATURES:
                city_parent = CITY_CENTER_PARENTS.get(place_id, prefecture)
                city = prefectures.get((province, city_parent), name)
                if city.removesuffix("市") == name.removesuffix("市") or feature in {"PPLC", "PPLA"}:
                    level = "city"
            else:
                city = parent or "其他区县"
            region = display_province
            if (feature == "ADM3" and parent and parent not in MUNICIPALITY_DIVISIONS
                    and parent.removesuffix("市") != display_province):
                region = f"{display_province} · {parent}"
        elif country == "TW":
            display_province = TERRITORIES[country]
            if feature == "ADM2":
                level, city = "city", name
            else:
                city = taiwan_cities.get(prefecture)
                if not city:
                    raise ValueError(f"Missing Taiwan city parent for district {place_id}: {prefecture}")
                level = "district"
            region = display_province if level == "city" else f"{display_province} · {city}"
        else:
            display_province = TERRITORIES[country]
            city = display_province
            level = "city" if feature == "PPLC" else "district"
            region = "" if level == "city" else display_province

        ui_rows.append([f"geo-{place_id}", name, region, latin_name, display_province, city, level])
        literal = json.dumps(name, ensure_ascii=False)
        native_rows.append(f'    {{{place_id}, {latitude}, {longitude}, u8{literal}}},\n')
        counts[country, feature] += 1

    required = {"geo-1809103", "geo-1814826", "geo-6571345", "geo-1668338", "geo-1668646",
                "geo-1819729", "geo-1818224", "geo-1821274", "geo-11875154"}
    present = {row[0] for row in ui_rows}
    if len(ui_rows) < 3800 or not required <= present:
        raise ValueError(f"GeoNames input omitted expected places: {sorted(required - present)}")
    cities = {(row[4], row[5]) for row in ui_rows if row[6] == "city"}
    for place_id, name, _, _, province, city, level in ui_rows:
        if level == "district" and city not in {"省直辖", "其他区县"} and (province, city) not in cities:
            raise ValueError(f"Missing city row for {place_id} ({name}): {province} / {city}")

    ui_lines = ",\n".join(json.dumps(row, ensure_ascii=False, separators=(",", ":")) for row in ui_rows)
    paths = {
        "ui/assets/weather/locations.json": f"[\n{ui_lines}\n]\n",
        "core/weather/china_locations.inc": (
            "// Generated by tools/generate-china-weather-locations.py. GeoNames (CC BY 4.0).\n"
            + "".join(native_rows)
        ),
    }
    for relative, content in paths.items():
        target = output_root / relative
        expected = content.encode("utf-8")
        if verify:
            if not target.exists() or target.read_bytes() != expected:
                raise ValueError(f"Generated data differs from {target}")
        else:
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(expected)
        print(f"{relative} {len(expected)} bytes")
    print(f"{len(ui_rows)} rows {dict(sorted(counts.items()))}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archives", nargs=4, type=Path, metavar=("CN.zip", "TW.zip", "HK.zip", "MO.zip"),
                        help="GeoNames country snapshots in CN, TW, HK, MO order")
    for country in ("cn", "tw", "hk", "mo"):
        parser.add_argument(f"--sha256-{country}", help=f"expected SHA-256 digest of {country.upper()}.zip")
    parser.add_argument("--verify", action="store_true", help="compare existing indexes against the snapshots")
    options = parser.parse_args()
    archives = dict(zip(("CN", "TW", "HK", "MO"), options.archives))
    for country, archive in archives.items():
        if not archive.is_file():
            parser.error(f"missing GeoNames archive: {archive}")
        if archive.stat().st_size > MAX_ARCHIVE_BYTES:
            parser.error(f"{country}.zip exceeds the compressed input limit")
        expected = getattr(options, f"sha256_{country.lower()}")
        if expected:
            digest = hashlib.sha256(archive.read_bytes()).hexdigest()
            if digest.lower() != expected.lower():
                parser.error(f"unexpected {country}.zip SHA-256 digest {digest}")
    generate(archives, ROOT, options.verify)
