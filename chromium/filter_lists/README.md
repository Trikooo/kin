# Bundled filter lists

The preview builds its native adblock engine from these lists on first run,
then writes a binary cache to `~/.cache/kin/filters.bin`. Later launches load
the cache and only rebuild when a list file is newer.

| File | Source | License |
| --- | --- | --- |
| `kin_default_filters.txt` | Kin's starter list | Part of this repository |
| `easylist.txt` | <https://easylist.to/easylist/easylist.txt> | GPL-3.0-or-later / CC BY-SA 3.0 (dual) |
| `easyprivacy.txt` | <https://easylist.to/easylist/easyprivacy.txt> | GPL-3.0-or-later / CC BY-SA 3.0 (dual) |
| `peter_lowe.txt` | <https://pgl.yoyo.org/adservers/> | Published for reuse; see the site |

EasyList and EasyPrivacy are attributed to
[The EasyList authors](https://easylist.to/). Their licence text is at
<https://easylist.to/pages/licence.html>.

Refresh all third-party lists with:

```bash
make filters
```

Set `KIN_REBUILD_FILTERS=1` when launching the preview to force a cache
rebuild without touching the list timestamps.
