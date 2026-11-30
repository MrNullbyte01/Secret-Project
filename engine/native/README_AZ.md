# NULL-VI Native D3D12 Host

**Status: 0.1.0 — öz yazdığımız Windows qrafika/GPU host qatının başlanğıcıdır. Hələ tam Xbox emulatoru və ya GTA VI compatibility runtime deyil.**

Bu modul NULL-VI layihəsinin öz C++/D3D12 kodudur. O, engine/vendor/vice-tay daxilindəki Xbox uyğunluq runtime-ından ayrıdır.

## Hazırda işləyən hissələr

- DXGI adapterlərinin aşkarlanması; yüksək performanslı adapter və NVIDIA üstünlüyü.
- Direct3D 12 device yaradılması və feature-level fallback.
- DXGI local/non-local memory budget və cari istifadənin oxunması.
- 4 GB VRAM sinfi üçün konservativ büdcə: local budget-in 25%-i ehtiyat saxlanılır, cari boş büdcənin maksimum 85%-i istifadə planına daxil edilir, upload limiti 256 MiB, transient limiti 384 MiB.
- Microsoft DXC vasitəsilə HLSL → DXIL kompilyasiyası.
- Windows CNG ilə SHA-256 əsaslı shader cache.
- Büdcə hesablaması və VRAM tükənməsi üçün C++ unit testləri.

Bunlar əvvəlcədən VRAM ayırmır, yalnız yuxarı limitlər təyin edir. Tam allocator sonradan DXGI budget dəyişikliklərini izləməli və təzyiq zamanı resursları boşaltmalıdır.

## Build və test (Windows 10/11, Visual Studio 2022)

~~~
cmake -S engine/native -B engine/native/build -A x64
cmake --build engine/native/build --config Release --parallel
ctest --test-dir engine/native/build -C Release --output-on-failure
.\engine\native\build\Release\nullvi-host.exe
~~~

HLSL compile üçün Microsoft DXC qurulmalı və dxc.exe PATH-də olmalıdır. Alternativ olaraq:

~~~
$env:NULLVI_DXC_PATH = "C:\Tools\DXC\bin\x64\dxc.exe"
.\engine\native\build\Release\nullvi-host.exe --compile .\engine\native\shaders\diagnostic.hlsl ps_6_0 ps_main
~~~

Birinci parametr HLSL faylı, sonra target profile və entry point-dir. Eyni shader yenidən compile ediləndə SHA-256 cache-dən istifadə olunur.

## Shader sərhədi

Bu modul yalnız özümüzün və ya istifadəçinin verdiyi HLSL source-u compile edir. Xbox-a məxsus shader container-ləri, RDNA 2 machine code-u və oyunun shader metadata-sını hələ parse/translate etmir. GTA VI üçün xüsusi shader translation hazırda Rust supervisor vasitəsilə çağırılan pinned Vice-Tay/VIctory runtime tərəfindən edilir. Diaqnostik HLSL compile-ı oyunun shader-lərinin compile edilməsi kimi təqdim etmirik.

## RTX 3050 Ti üçün yaddaş siyasəti

Host 4 GiB VRAM-ın hamısını prosesi üçün əlçatan saymır; DXGI-nin dinamik local-memory budget göstəricisini əsas götürür. Shared memory ayrıca göstərilir və dedicated VRAM kimi hesablanmır. 24 GiB sistem RAM-ı 24 GiB VRAM demək deyil.

## Hələ yazılmalı olan hissələr

- Xbox GDK/kernel import resolver və title loader.
- Oyunun Xbox GPU virtual-address və resource-heap uyğunluğu.
- RDNA 2/XG shader container parser və recompiler.
- Oyunun D3D12 command list, descriptor heap və fence virtualizasiyası.
- Audio, controller, storage və platform xidmətləri.
- Təkcə native host üzərindən end-to-end GTA VI launch.

Bunlar ayrıca böyük mərhələlərdir. Hazırda oyun üçün upstream compatibility runtime istifadə olunur; öz D3D12 host qatımız isə sonradan genişləndirib inteqrasiya edə biləcəyimiz real başlanğıcdır.
