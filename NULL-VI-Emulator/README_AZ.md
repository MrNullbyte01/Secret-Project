# NULL VI Compatibility Console

**Versiya:** 0.2.1  
**Status:** Windows üçün eksperimental köməkçi alətlər — Xbox emulator nüvəsi və GTA VI portu deyil.

NULL VI sistem monitorinqi, hardware hesabatı və rəsmi Vice-Tay CLI üçün başladılma skripti təqdim edir. Oyun faylları, firmware, açarlar və proprietary SDK faylları daxil deyil.

## Hədəf kompüter

- Intel Core i5-12450H — 8 nüvə / 12 məntiqi axın
- NVIDIA GeForce RTX 3050 Ti Laptop GPU — 4 GB VRAM
- 24 GB RAM
- Windows 11
- C diskində 177.7 GB boş yer

## Vacib reallıq

Cari Vice-Tay README-si layihənin RTX 4090 sistemində test edildiyini və 32 GB və ya daha çox RAM tövsiyə etdiyini bildirir. Sənin 4 GB VRAM və 24 GB RAM sistemin bu test bazasından aşağıdır. Layihənin bir testində oyun yaddaş istifadəsi təxminən 27 GB-a çatıb. Buna görə 30 FPS real render və ya 60 FPS təqdim olunan görüntü zəmanəti yoxdur.

## Quraşdırma və hardware hesabatı

    py -m pip install -r requirements.txt
    py null_vi_launcher.py
    py check_hardware.py
    py -m unittest discover -s tests -v

## Vice-Tay üçün yenilənmiş başladılma skripti

Skript cari upstream CLI formatından istifadə edir:

    vice-tay.exe play "game_scarlett_master.exe" --series-s --res 1440 --dlss performance --framegen 2 --fg-type auto --fps 1000 --set VICE_TAY_BVH_BUILDER=0

Sənin RTX 3050 Ti kartında --fg-type auto AMD FSR 3 frame generation seçməlidir. DLSS Frame Generation RTX 40 və daha yeni kartlar üçündür.

### Dry run

    .\RUN_3050TI_VICETAY_EXPERIMENTAL.ps1 -GameExe "D:\YourGame\game_scarlett_master.exe" -ViceTayExe "D:\Vice-Tay\target\release\vice-tay.exe" -DryRun

### Vice-Tay-i yenidən build edib başlatmaq

    .\RUN_3050TI_VICETAY_EXPERIMENTAL.ps1 -GameExe "D:\YourGame\game_scarlett_master.exe" -ViceTayRoot "D:\Vice-Tay" -Build

FSR 3 fayllarını rəsmi mənbədən endirmək üçün -FetchFsr parametrini əlavə et. Skript bu faylları yalnız həmin parametr veriləndə endirir.

### Profil

- Series S — 1280×720 daxili render
- 1440p çıxış
- DLSS Performance
- 2× Frame Generation, automatic backend
- Ray tracing BVH builder söndürülür
- Əlavə FPS limiti götürülür

F3 statistik panelini aç. RENDER FPS ilə generated/presented FPS-i ayrı qiymətləndir.

## Məhdudiyyətlər

Bu profilin məqsədi sistemdə 30 real render FPS-ə yaxınlaşmağın mümkün olub-olmadığını ölçməkdir. 2× Frame Generation görüntüdəki kadr sayını artıra bilər, lakin real render FPS-i və input cavabını ikiqat artırmır.

İlk açılışda shader-lərin tərcüməsi səbəbindən donmalar ola bilər. Loglar:

    %LOCALAPPDATA%\vice-tay\logs

Yalnız qanuni istifadə hüququna malik olduğun oyun fayllarından istifadə et. Oyun dump-ları, firmware, açarlar və proprietary DLL-ləri GitHub-a yükləmə.
