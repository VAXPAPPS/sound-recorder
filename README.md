# VAXP Sound Recorder

Studio-grade native sound recorder for VAXP OS, built with C++20 and the **ENKI** reactive UI framework.

## Features

- **Live Studio Waveform & Dual-Channel VU Metering** with peak hold and clipping indicators
- **Quality Presets**: 48 kHz Stereo, 44.1 kHz Mono, and 96 kHz Hi-Res WAV recording
- **Speech Noise Gate** and adjustable **Input Gain**
- **Chapter Markers** (`M`) during recording with click-to-seek playback
- **Variable-Speed Playback** (`0.75×` – `2×`) and `±5s` skip controls
- **Recordings Library Sidebar** with inline rename, delete confirmation, and folder access (`Ctrl+O`)
- **Sovereign D-Bus Global Menu** integration
- **Live Localization & Full RTL Support** powered by `enki::I18n` (`.po` catalogs and automatic OS locale switching)

## Building & Installing

```bash
meson setup build --prefix=/usr --buildtype=release
ninja -C build
sudo ninja -C build install
```

To build a `.deb` package:

```bash
./package.sh
```

## Supported Languages (46 Languages — 100% Complete)

All **46** localization catalogs in `locales/` are **100% complete** (**66 / 66** translated strings each, verified with `msgfmt --check`):

| Code | Language | Completion |
| :--- | :--- | :---: |
| `ar` | Arabic (العربية) — *RTL* | 100% (66/66) |
| `az_AZ` | Azerbaijani (Azərbaycan) | 100% (66/66) |
| `bg_BG` | Bulgarian (Български) | 100% (66/66) |
| `bn_BD` | Bengali (বাংলা) | 100% (66/66) |
| `ca_ES` | Catalan (Català) | 100% (66/66) |
| `ckb_IQ` | Central Kurdish (کوردیی ناوەندی) — *RTL* | 100% (66/66) |
| `cs_CZ` | Czech (Čeština) | 100% (66/66) |
| `da_DK` | Danish (Dansk) | 100% (66/66) |
| `de_DE` | German (Deutsch) | 100% (66/66) |
| `el_GR` | Greek (Ελληνικά) | 100% (66/66) |
| `en_US` | English (US) | 100% (66/66) |
| `es_ES` | Spanish (Español) | 100% (66/66) |
| `et_EE` | Estonian (Eesti) | 100% (66/66) |
| `fa_IR` | Persian (فارسی) — *RTL* | 100% (66/66) |
| `fi_FI` | Finnish (Suomi) | 100% (66/66) |
| `fil_PH` | Filipino (Filipino) | 100% (66/66) |
| `fr_FR` | French (Français) | 100% (66/66) |
| `hi_IN` | Hindi (हिन्दी) | 100% (66/66) |
| `hr_HR` | Croatian (Hrvatski) | 100% (66/66) |
| `hu_HU` | Hungarian (Magyar) | 100% (66/66) |
| `id_ID` | Indonesian (Bahasa Indonesia) | 100% (66/66) |
| `it_IT` | Italian (Italiano) | 100% (66/66) |
| `ja_JP` | Japanese (日本語) | 100% (66/66) |
| `kk_KZ` | Kazakh (Қазақша) | 100% (66/66) |
| `ko_KR` | Korean (한국어) | 100% (66/66) |
| `lt_LT` | Lithuanian (Lietuvių) | 100% (66/66) |
| `lv_LV` | Latvian (Latviešu) | 100% (66/66) |
| `ms_MY` | Malay (Bahasa Melayu) | 100% (66/66) |
| `nb_NO` | Norwegian Bokmål (Norsk bokmål) | 100% (66/66) |
| `nl_NL` | Dutch (Nederlands) | 100% (66/66) |
| `pl_PL` | Polish (Polski) | 100% (66/66) |
| `pt_BR` | Portuguese — Brazil (Português) | 100% (66/66) |
| `ro_RO` | Romanian (Română) | 100% (66/66) |
| `ru_RU` | Russian (Русский) | 100% (66/66) |
| `sk_SK` | Slovak (Slovenčina) | 100% (66/66) |
| `sl_SI` | Slovenian (Slovenščina) | 100% (66/66) |
| `sr_RS` | Serbian (Српски) | 100% (66/66) |
| `sv_SE` | Swedish (Svenska) | 100% (66/66) |
| `th_TH` | Thai (ไทย) | 100% (66/66) |
| `tr_TR` | Turkish (Türkçe) | 100% (66/66) |
| `uk_UA` | Ukrainian (Українська) | 100% (66/66) |
| `ur_PK` | Urdu (اردو) — *RTL* | 100% (66/66) |
| `uz_UZ` | Uzbek (Oʻzbekcha) | 100% (66/66) |
| `vi_VN` | Vietnamese (Tiếng Việt) | 100% (66/66) |
| `zh_CN` | Chinese — Simplified (简体中文) | 100% (66/66) |
| `zh_TW` | Chinese — Traditional (繁體中文) | 100% (66/66) |

