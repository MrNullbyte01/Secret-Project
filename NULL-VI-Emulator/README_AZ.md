# NULL VI Compatibility Console

**Versiya:** 0.2.2 — RTX 3050 Ti low-memory profili

NULL VI sistem monitorinqi, hardware hesabatı və Vice-Tay üçün optimallaşdırılmış başladılma skripti təqdim edir. Bu, ayrıca Xbox emulator nüvəsi və ya GTA VI portu deyil.

## Hədəf kompüter

- Intel Core i5-12450H — 8 nüvə / 12 axın
- RTX 3050 Ti Laptop GPU — 4 GB VRAM
- 24 GB RAM (Windows-da 23.6 GiB görünür)
- Windows 11
- C diskində 177.7 GB boş yer

## Cari upstream kodunda tapılan vacib problem

Vice-Tay-in cari mənbə kodu Series S rejimini müvəqqəti bloklayır: 2026-11-30 tarixli sınaqda oyun ağ ekranda qalıb, NVIDIA driver ilişib və kompüter donub. Buna görə yeni skript --series-s istifadə etmir.

Cari source 8 GB-dan az VRAM üçün avtomatik olaraq 1080to1440 render profilini, DLSS Performance rejimini və 256 MiB GPU buffer büdcəsini seçir. 8 fiziki CPU nüvəsində 3 pipeline worker seçilir.

Windows 23.6 GiB RAM göstərdiyinə görə Vice-Tay bunu 24 GiB-a yuvarlaqlaşdırır və <24 GiB optimallaşdırması aktiv olmur. Skript ölçülmüş RAM-ı aşağı yuvarlaqlaşdırıb --set VICE_TAY_MACHINE_RAM_GB=23, --set VICE_TAY_MACHINE_CARD_GB=4 and --set VICE_TAY_MACHINE_CORES=8 ötürür. Bu, upstream kodunda mövcud olan daha konservativ yaddaş rejimini aktivləşdirir.

## İstifadə

Əvvəl Vice-Tay klonunu yenilə, sonra NULL VI qovluğunda PowerShell aç:

    .\RUN_3050TI_VICETAY_EXPERIMENTAL.ps1 -GameExe "D:\YourGame\game_scarlett_master.exe" -ViceTayRoot "D:\Vice-Tay" -Build -DryRun

Normal başlanğıc — əvvəlcə real render FPS ölçmək üçün Frame Generation bağlıdır:

    .\RUN_3050TI_VICETAY_EXPERIMENTAL.ps1 -GameExe "D:\YourGame\game_scarlett_master.exe" -ViceTayRoot "D:\Vice-Tay" -Build

Sonra FSR 3 Frame Generation sınağı:

    .\RUN_3050TI_VICETAY_EXPERIMENTAL.ps1 -GameExe "D:\YourGame\game_scarlett_master.exe" -ViceTayRoot "D:\Vice-Tay" -Build -EnableFrameGeneration

İstəyə görə shader-ləri əvvəlcədən hazırlamaq üçün -PreloadShaders əlavə et.

Skript YES təsdiqindən sonra vice-tay-settings.txt faylının timestamp ilə ehtiyat nüsxəsini saxlayır. Yalnız cari test profilinə mane ola bilən F1 parametrlərini (console, resolution, DLSS, frame generation, FG type və FPS cap) dəyişir; digər parametrlər qorunur. DryRun heç bir faylı dəyişmir.

## Profil

- --res 1080to1440 — 4 GB GPU üçün 1080to1440 rejimi.
- --dlss auto — 4 GB GPU üçün Performance.
- --framegen 0 — ilkin testdə əlavə 1.5-2 GB yaddaş rezervini aradan qaldırır.
- VICE_TAY_BVH_BUILDER=0 — ray tracing builder söndürülür.
- VICE_TAY_MACHINE_RAM_GB=23 — daha konservativ yaddaş parametrləri.
- 3 pipeline worker — 8 nüvəli CPU üçün upstream-in avtomatik seçimi.

-EnableFrameGeneration aktiv ediləndə skript rəsmi NVIDIA Streamline/DLSS və AMD FSR 3 fayllarını endirir. RTX 30-da auto FSR 3 seçir. FSR 3-ün işləməsi üçün DLSS upscaling aktiv olmalıdır. Frame Generation real render FPS-i artırmır və əlavə GPU yaddaşı tutur.

## Məhdudiyyət

Upstream RTX 4090 və 32 GB+ RAM sistemi ilə test edilib. 3050 Ti 4 GB / 23.6 GiB sistem üçün 30 FPS nəticəsi dərc edilməyib. Pagefile avtomatik idarəetmədə saxlanmalıdır; yaddaş ayrılması problemini azalda bilər, amma paging performansı kəskin zəiflədə bilər. VICE_TAY_FILE_BACKED_PAGES yalnız Wine üçündür və Windows profilində istifadə edilmir.

F3 panelində Render FPS, Presented FPS və memory göstəricilərini ayrı yoxla. Loglar:

    %LOCALAPPDATA%\vice-tay\logs
