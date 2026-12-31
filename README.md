# ChronoIEM `v2.4.0` — Персональний Сценічний Wi-Fi Моніторинг Музикантів (`< 5 мс`, `CMON2`)

[![Suite Release](https://img.shields.io/badge/LanVid_Suite-v6.5.0-0A84FF?style=flat-square&logo=github)](https://github.com/Manul02-NDN/lanvid/releases/latest)
[![Android APK](https://img.shields.io/badge/Android_APK-ChronoIEM_Monitor-3DDC84?style=flat-square&logo=android&logoColor=white)](https://github.com/Manul02-NDN/lanvid/releases/latest/download/ChronoIEM-Monitor-latest.apk)
[![ChronoOS Server](https://img.shields.io/badge/ChronoOS-v2.4.0-2EA043?style=flat-square)](https://github.com/Manul02-NDN/ChronoOS/releases/latest)
[![License: MIT](https://img.shields.io/badge/License-MIT-blue?style=flat-square)](LICENSE)

> **English Summary:** **ChronoIEM v2.4.0** (integrated into **LanVid & CrossLink Studio Suite v6.5.0** and **ChronoOS v2.4.0**) is a 100% sovereign, MIT-licensed, zero-dependency personal In-Ear Monitoring (IEM) system over standard Wi-Fi 6 / 6E for Android (`AAudio EXCLUSIVE MMAP`) and iOS (`RemoteIO AudioUnit`) smartphones. Achieves **~4.0 ms end-to-end latency** on dedicated stage Wi-Fi 6 APs with `0` algorithmic lookahead, `0` RT heap allocations (`rt_alloc == 0`), server-side `0-sample` per-musician DSP (3-band EQ, Compressor, Room Reverb, Stereo Width, Hearing Guard Limiter), and instant QR / PIN stage pairing across 16 stereo buses.

**ChronoIEM `v2.4.0`** — повністю відкрита (`100% MIT`, без сторонніх бібліотек і пропрієтарних SDK) система персонального вушного моніторингу музикантів через стандартний Wi-Fi 6 / 6E для смартфонів Android та iOS, десктопного хаба `ChronoIEM_Hub` і виділеного аудіосервера [`ChronoOS v2.4.0`](https://github.com/Manul02-NDN/ChronoOS). Передає на смартфон музиканта вже зведений сервером персональний стереомікс із нульовою алгоритмічною затримкою DSP.

---

## Завантаження готових клієнтів (`Suite v6.5.0`)

- **Android клієнт музиканта (`.apk`):** **[`ChronoIEM-Monitor-latest.apk`](https://github.com/Manul02-NDN/lanvid/releases/latest/download/ChronoIEM-Monitor-latest.apk)**
- **Десктопний хаб Windows x64 (`ChronoIEM_Hub.exe` + `chrono_iemd.exe`):** **[`LanVid-Suite-Windows-x64-Setup.exe`](https://github.com/Manul02-NDN/lanvid/releases/latest/download/LanVid-Suite-Windows-x64-Setup.exe)**
- **macOS (`arm64`) / Linux (`x86_64`):** **[`LanVid-Suite-macOS.pkg`](https://github.com/Manul02-NDN/lanvid/releases/latest/download/LanVid-Suite-macOS.pkg)** · **[`lanvid-suite_amd64.deb`](https://github.com/Manul02-NDN/lanvid/releases/latest/download/lanvid-suite_amd64.deb)**
- **Виділений сервер `ChronoOS v2.4.0` (вбудовані 16 шин IEM + QR на `:8080` і в `ChronoControl`):** **[`chrono_os_installer.iso`](https://github.com/Manul02-NDN/ChronoOS/releases/latest/download/chrono_os_installer.iso)**

---

## Архітектура та переваги

- **Протокол `CMON2 Turbo` (`UDP :50220` Аудіо / `:50221` Керування):**
  - Надкороткі фрейми **`0.50 мс`** (`24 семпли @ 48 кГц`) із безпакетним відновленням втрат **`Twin-Tail` (`T-1`, `T-2`)** усередині однієї компактної дейтаграми `<= 376 B` (ідеально для Wi-Fi 6 OFDMA).
  - Апаратне маркування трафіку `DSCP EF 46` / `WMM AC_VO` (Windows `qwave.dll` QoS2 та Linux `SO_PRIORITY=6`) і мікрорознесення **`Quasi-TDMA` (`+60 мкс` на шину)** для одночасної роботи до **16 музикантів**.
- **Серверний мікс + `0-sample` DSP на кожній із 16 стереошин:**
  - Смартфон керує рівнями всіх каналів/стемів (`More Me`, групи, панорама) та власним 0-семпловим DSP-ланцюгом на сервері (3-смуговий еквалайзер, компресор, сценічна реверберація кімнати, стереоширина `0..200%`, захисний лімітер слуху `-1 dBFS`), отримуючи по повітрю лише 1 готову стереопару з мінімальним навантаженням на радіоефір і батарею.
- **Легка сценічна авторизація (QR / PIN / Tap-to-Request):**
  - Миттєве підключення скануванням QR-коду з екрана `ChronoIEM_Hub`, вебконсолі `ChronoOS :8080` або пульта `ChronoControl` із криптографічною прив'язкою шини `HMAC-SHA256-64`.
- **Чисті нативні клієнти:**
  - **Android:** прямий `<aaudio/AAudio.h>` `AAUDIO_SHARING_MODE_EXCLUSIVE` + `MMAP`, `WIFI_MODE_FULL_LOW_LATENCY`, урахування системних вирізів екрана (`WindowInsets` / Safe Area), 120 Гц UI.
  - **iOS:** прямий `AudioUnit (RemoteIO)` 32/64-семпловий колбек + `SwiftUI`.
  - **Desktop (`ChronoIEM_Hub`):** спільна пам'ять `Local\ChronoIEM_Input256_v2` із `BroadcastDAW` / `CrossLink`, підтримка `lanvid::fs` UTF-16 для кириличних шоу-файлів `.iemshow` та автоматичне приглушення (ducking) при виклику режисера з `LanVid Intercom`.

---

## Збірка та сертифікаційні тести (`12 / 12 ctest PASS`)

```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --parallel
ctest --test-dir build --output-on-failure
```

## Ліцензія
100% **[MIT License](LICENSE)**.
