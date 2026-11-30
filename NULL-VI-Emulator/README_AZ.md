# NULL VI Emulator — Milestone 01

**Status:** erkən launcher/monitorinq prototipi. Bu layihə hələ Xbox emulator nüvəsi deyil və GTA VI-nı müstəqil şəkildə işə sala bilməz.

## Məqsəd

NULL VI ilk mərhələdə Windows 11 üçün aşağıdakıları verir:

- CPU, RAM və NVIDIA GPU monitorinqi;
- NVIDIA GPU istifadə faizi, VRAM istifadəsi və temperaturu (`nvidia-smi` vasitəsilə);
- AnyXboxX kimi ayrıca quraşdırılmış runtime-ı seçmək və komanda arqumentləri ilə başlatmaq;
- 720p çıxış üçün eksperimental profil və upstream README-də göstərilən 1080p çıxış arqumenti;
- Parametrləri `config.json`-da saxlamaq və hadisələri `null_vi.log` faylına yazmaq.

## Sənin hədəf sistemin

- CPU: Intel Core i5-12450H
- GPU: NVIDIA GeForce RTX 3050 Ti Laptop GPU, 4 GB VRAM
- RAM: 24 GB
- OS: Windows 11

## Quraşdırma

1. ZIP-i çıxart.
2. Python 3.10 və ya daha yeni versiyanı quraşdır (Windows üçün `python.org`-dan; quraşdırarkən **Add Python to PATH** seç).
3. `INSTALL.bat` faylını işə sal.
4. Sonra `RUN.bat` faylını aç.

Alternativ olaraq terminalda:

```powershell
py -m pip install -r requirements.txt
py null_vi_launcher.py
```

## Runtime qoşmaq

1. `AnyXboxX` layihəsini yalnız onun rəsmi GitHub deposundan əldə et və qurma təlimatlarına əməl et.
2. Özünə qanuni şəkildə məxsus oyun/build fayllarından istifadə et. Launcher heç bir oyun faylı, açar və ya firmware daxil etmir.
3. NULL VI-də runtime executable (`anyxboxx.exe`) yolunu seç.
4. Runtime-ın öz sənədlərində göstərilən iş qovluğunu və arqumentləri daxil et.
5. Əvvəlcə `run` kimi minimal arqumentlərlə test et. Digər profillər eksperimentaldır və həmin build-də yoxlanmalıdır.

## Performans barədə vacib qeyd

Yüksək səviyyəli GPU ilə bildirilən emulator test nəticələri RTX 3050 Ti 4 GB / i5-12450H sisteminə köçürülə bilməz. 24 GB RAM və 4 GB VRAM ciddi məhdudiyyətlərdir. **40–60 FPS hazırda təsdiqlənmiş nəticə deyil və vəd edilmir.**

NULL VI bu mərhələdə Windows-da gizli parametrləri, registry-ni, driver-i və ya oyun fayllarını dəyişmir; overclock etmir və fon proseslərini avtomatik bağlamır.

## Fayllar

- `null_vi_launcher.py` — GUI və monitorinq
- `config.json` — runtime parametrləri (ilk işə salınmada yaranır)
- `null_vi.log` — runtime və diaqnostika jurnalı
- `requirements.txt` — Python asılılığı

## Məlum məhdudiyyətlər

- FPS overlay və frametime capture hələ yoxdur.
- GPU telemetriyası üçün NVIDIA driver quraşdırmasında `nvidia-smi` əlçatan olmalıdır.
- CPU temperaturu hazırda göstərilmir.
- AnyXboxX runtime-ı bu ZIP-in içində deyil.
- Hər hansı runtime parametri upstream layihənin öz sənədi ilə uyğunlaşdırılmalıdır.

## Mənbələr

- AnyXboxX: https://github.com/LooperSalty/AnyXboxX
- Rockstar GTA VI platform information: https://support.rockstargames.com/articles/4QfG4FmZCf5W1gS8jy4UVT/grand-theft-auto-vi-platform-editions-and-versions
