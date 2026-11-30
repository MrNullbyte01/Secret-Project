# NULL VI Compatibility Console

**Versiya:** 0.2.0  
**Status:** Windows üçün eksperimental köməkçi alətlər — **Xbox emulator nüvəsi və GTA VI portu deyil**.

NULL VI sadə runtime launcher, yalnız oxuma rejimində sistem monitorinqi, command-line hardware hesabatı və açıq mənbəli Vice-Tay runtime-ı üçün eksperimental PowerShell skripti təqdim edir. GTA VI, Xbox firmware-i, açarlar və proprietary oyun faylları daxil deyil. Windows registry-sinə, driver-lərə, enerji parametrlərinə və GPU tezliklərinə müdaxilə etmir.

## Hədəf kompüter
- Intel Core i5-12450H
- NVIDIA GeForce RTX 3050 Ti Laptop GPU (4 GB VRAM)
- 24 GB RAM
- Windows 11 x64

## Reallıq yoxlaması

Vice-Tay-in cari README sənədində NVIDIA build-in RTX 4090 və 32 GB və ya daha çox RAM olan sistemdə sınaqdan keçirildiyi yazılıb. Sənədlərdə Series S 720p daxili render profili, DLSS Super Resolution və 2x frame generation seçimləri var. DLSS Frame Generation RTX 40 və daha yeni kartlar tələb edir; avtomatik backend seçimi RTX 30 kartında AMD FSR 3 istifadə edə bilər. Bu, RTX 3050 Ti laptopunda təsdiqlənməmiş eksperimentdir.

AnyXboxX sənədləri 32 GB RAM və sistem diskində 30 GB-dan çox boş yer tövsiyə edir; aşağı yaddaşlı GPU profilləri 8 GB və 12 GB-dır, 4 GB profili yoxdur. AnyXboxX-in dərc etdiyi performans ölçmələri RTX 4070 SUPER və Core i7-13700KF sistemində aparılıb.

4 GB VRAM və 24 GB RAM ilə bu sistem **eksperimentaldır və sənədləşdirilmiş yaddaş tövsiyələrindən aşağıdır**. NULL VI oyunun açılacağına və ya müəyyən FPS verəcəyinə zəmanət vermir. Frame generation ilə göstərilən FPS həqiqi render FPS-i ilə eyni deyil.

## Quraşdırma və işə salma

    py -m pip install -r requirements.txt
    py null_vi_launcher.py

GUI olmadan hardware hesabatı:

    py check_hardware.py
    py check_hardware.py --json
    py check_hardware.py --report hardware-report.txt

Sadə generic launcher interfeysi üçün əvvəl INSTALL.bat, sonra RUN.bat faylını aç.

## Eksperimental Vice-Tay profili

1. Vice-Tay-i onun rəsmi təlimatına əsasən build et: https://github.com/TaynanGT/Vice-Tay
2. Şəxsi oyun fayllarını bu repozitoriyadan kənarda saxla. Oyun qovluğunda game_scarlett_master.exe olmalıdır.
3. NULL-VI-Emulator qovluğunda PowerShell aç və əvvəlcə dry-run et:

    .\RUN_3050TI_VICETAY_EXPERIMENTAL.ps1 -GameExe "D:\YourGame\game_scarlett_master.exe" -ViceTayExe "D:\Vice-Tay\target\release\vice-tay.exe" -DryRun

4. Parametrləri yoxla. Sınağı başlatmaq üçün -DryRun parametrini çıxar; skript səndən YES yazmağı istəyəcək.

Profil Series S (720p daxili render), 1440p çıxış, DLSS Performance, avtomatik backend ilə 2x frame generation və ray-tracing BVH builder-in söndürülməsini seçir. RTX 30 kartında FSR 3 istifadə etməsi gözlənilir, amma bu laptopda test edilməyib. Bu üsul generated kadrlar yarada bilər, real 60 FPS-ə zəmanət vermir.

Ətraflı: docs/RTX_3050_TI_VICETAY.md

## Testlər

    py -m unittest discover -s tests -v

## Layihə faylları
- null_vi_launcher.py — əvvəlki generic Tkinter runtime launcher və sadə monitorinq
- hardware.py — sistem telemetriyası
- check_hardware.py — command-line hardware hesabatı
- RUN_3050TI_VICETAY_EXPERIMENTAL.ps1 — təsdiq tələb edən sınaq skripti
- tests/ — unit testlər
- docs/ — hardware məhdudiyyətləri və sınaq qeydləri

NULL_VI_Emulator_v0.1.0.zip köhnə prototipdir və 0.2.0 source paketini əhatə etmir.

## Upstream layihələr
- Vice-Tay — VIctory əsaslı NVIDIA build-i
- AnyXboxX — Xbox Series uyğunluq prototipi

Yalnız qanuni istifadə hüququna malik olduğun oyun fayllarından istifadə et. Oyun fayllarını, firmware, açarları, Streamline DLL-lərini və şəxsi dump-ları GitHub-a yükləmə.
