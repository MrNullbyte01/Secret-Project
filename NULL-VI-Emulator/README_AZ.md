# NULL VI Compatibility Console

**Versiya:** 0.2.0  
**Status:** Windows üçün köməkçi launcher və hardware yoxlayıcısı — **Xbox emulator nüvəsi və GTA VI portu deyil**.

NULL VI kompüter göstəricilərini oxuyur, seçdiyin qovluqları yoxlayır, hardware hesabatı yaradır və rəsmi AnyXboxX launcher proqramını açır. GTA VI, Xbox firmware-i, açarlar və müəllif hüquqları ilə qorunan oyun faylları daxil deyil. Oyun fayllarına, Windows registry-sinə, driver-lərə, enerji parametrlərinə və GPU tezliklərinə müdaxilə etmir.

## Hədəf kompüter
- Intel Core i5-12450H
- NVIDIA GeForce RTX 3050 Ti Laptop GPU (4 GB VRAM)
- 24 GB RAM
- Windows 11 x64

## Reallıq yoxlaması

AnyXboxX sənədlərində AVX2 dəstəkli CPU, Windows 10/11 x64, Direct3D 12, Shader Model 6.6 və Mesh Shader dəstəyi olan GPU (NVIDIA RTX 20 və ya daha yeni), 32 GB RAM tövsiyəsi və sistem diskində 30 GB-dan artıq boş yer göstərilir. Sənədləşdirilən aşağı VRAM profilləri 8 GB və 12 GB-dır; **4 GB üçün rəsmi profil yoxdur**. Upstream performans ölçmələri RTX 4070 SUPER və Core i7-13700KF sistemində aparılıb, RTX 3050 Ti-də yox.

RTX 3050 Ti RTX 30 ailəsinə daxildir, amma 4 GB VRAM və 24 GB RAM səbəbindən bu konfiqurasiya **eksperimental və rəsmi dəstəksizdir**. Proqram oyunun açılacağına və ya müəyyən FPS verəcəyinə zəmanət vermir. Mövcud olmayan 4 GB emulator profili uydurmur.

## Quraşdırma və işə salma

PowerShell-də:

    py -m pip install -r requirements.txt
    py null_vi_launcher.py

GUI açmadan yalnız hardware hesabatı almaq üçün:

    py check_hardware.py
    py check_hardware.py --json
    py check_hardware.py --report hardware-report.txt

Alternativ olaraq INSTALL.bat, sonra RUN.bat faylını aç.

## AnyXboxX ilə istifadə
1. AnyXboxX-in rəsmi Releases səhifəsindən anyxboxx-launcher.exe faylını endir və yanaşı verilən .sha256 faylı ilə SHA-256 dəyərini yoxla.
2. Rəsmi AnyXboxX repozitoriyasını clone et. Seçdiyin release-in aktual təlimatına əməl et; həmin release tələb edirsə submodule-ları initialize et.
3. NULL VI daxilində rəsmi launcher .exe faylını, third_party/victory/Cargo.toml faylı olan AnyXboxX source qovluğunu və game_scarlett_master.exe faylı olan şəxsi oyun qovluğunu seç.
4. **Rəsmi AnyXboxX launcher-ını aç** düyməsinə bas. NULL VI oyun qovluğunun yolunu clipboard-a köçürəcək. Upstream launcher-ın Game folder səhifəsində həmin qovluğu seç.
5. Rust, MSVC, GPU imkanları, disk yeri və oyun qovluğu üçün son yoxlamanı rəsmi AnyXboxX Setup səhifəsində et. NULL VI hesabatı həmin yoxlamaları əvəz etmir.

Oyun faylları bu repozitoriyada yoxdur. Yalnız qanuni istifadə hüququna malik olduğun nüsxədən istifadə et. Oyun fayllarını, firmware, açarları, Streamline SDK DLL-lərini və şəxsi dump-ları repozitoriyaya yükləmə.

## Testlər

    py -m unittest discover -s tests -v

## Fayllar
- null_vi_launcher.py — Tkinter interfeysi
- hardware.py — sistem telemetriyası və hardware yoxlamaları
- check_hardware.py — command-line hardware hesabatı
- tests/ — parser və aşkarlama testləri
- docs/RTX_3050_TI.md — hədəf hardware məhdudiyyətləri və ehtiyatlı sınaq planı
- CHANGELOG.md — versiya tarixçəsi

NULL_VI_Emulator_v0.1.0.zip köhnə prototipdir və 0.2.0 versiyasını əhatə etmir.

## Upstream layihələr
- AnyXboxX — Xbox Series uyğunluq prototipi
- Vice-Tay — VIctory əsaslı ayrıca NVIDIA build-i; onun README sənədində RTX 4090 test sistemi və 32 GB+ RAM göstərilir
