# GeoNames 中国大陆、台湾、香港和澳门天气地点

Lume 使用 GeoNames Gazetteer 地点数据，按 Creative Commons Attribution 4.0 许可提供署名。数据来源为 2026 年 12 月 6 日快照：[GeoNames](https://www.geonames.org/) · [导出说明与授权](https://download.geonames.org/export/dump/readme.txt) · [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/)。

中国大陆、台湾、香港和澳门分别从 GeoNames 的 `CN.zip`、`TW.zip`、`HK.zip`、`MO.zip` 国家导出文件生成。脚本按固定 GeoNames 编号将坐标索引和 WebView 行政层级目录一起生成；使用前应保留原始 ZIP，并核对 SHA-256：

| 文件 | SHA-256 |
| --- | --- |
| CN.zip | `7e1d79e28b6d877b9f665340ad9dfdc25b8eeaa4793b82eea162e5d872f2029e` |
| TW.zip | `da1c604f531e9b0c9828150991de2b67cdff22dfbffdcca2884c8a60a206225e` |
| HK.zip | `c58dc76d9e3f1c0c7d91d637a407fad74c262233caa7eb21bdb24a9cabf8d370` |
| MO.zip | `92dfe03213db16573ad15bb98c131f05279cce5ee291c0e352cb6d5fab9fcc64` |

目录纳入大陆省级、地级、县级和部分城市条目；台湾 22 个市县级条目及 368 个区、乡镇条目；香港 18 个区；澳门 8 个堂区及地区条目。台湾的 ADM2 作为市县级选择，ADM3 作为区乡镇选择；香港和澳门源数据以区级 ADM1 为主，界面用各自的整体位置作为上级选项。澳门历史 ADM1H 记录和台湾 ADM4 村里记录不纳入。行政区的 GeoNames 坐标作为该地点的天气查询代表坐标，并不表示设备的 GPS 位置。

直辖市区县归入对应直辖市；已知的大陆省直辖县市归入「省直辖」。源数据缺少可核对地级归属的大陆条目放在本省的「其他区县」。地名选用中文别名，并把数据里出现的繁体字转换为简体显示。

使用 Python 3.9 或以上版本，从仓库根目录按顺序提供四份快照，可重建两份索引。附加 `--verify` 会对照检查现有索引：

```text
python native-rebuild/tools/generate-china-weather-locations.py CN.zip TW.zip HK.zip MO.zip --sha256-cn 7e1d79e28b6d877b9f665340ad9dfdc25b8eeaa4793b82eea162e5d872f2029e --sha256-tw da1c604f531e9b0c9828150991de2b67cdff22dfbffdcca2884c8a60a206225e --sha256-hk c58dc76d9e3f1c0c7d91d637a407fad74c262233caa7eb21bdb24a9cabf8d370 --sha256-mo 92dfe03213db16573ad15bb98c131f05279cce5ee291c0e352cb6d5fab9fcc64
```
