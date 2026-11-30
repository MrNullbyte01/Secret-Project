# NULL-VI Native D3D12 Host

**Status: 0.4.0 — öz yazdığımız native qrafika qatıdır. Hələ tam Xbox emulatoru və ya GTA VI compatibility runtime deyil.**

Bu modul NULL-VI layihəsinin öz C++/D3D12 kodudur. O, engine/vendor/vice-tay daxilindəki Xbox uyğunluq runtime-ından ayrıdır.

## Hazırda işləyən hissələr

- DXGI adapterlərinin aşkarlanması; yüksək performanslı adapter və NVIDIA üstünlüyü.
- D3D12 device yaradılması və faktiki Shader Model 6.6 / Mesh Shader Tier 1 capability probe.
- DXGI local/non-local memory budget və cari istifadənin oxunması.
- 4 GB VRAM sinfi üçün dinamik yaddaş siyasəti: local budget-in 25%-i ehtiyat saxlanılır, cari boş budget-in maksimum 85%-i istifadə planına daxil edilir, upload limiti 256 MiB, transient limiti 384 MiB.
- D3D12 committed-resource allocator: buffer və 2D texture yaradır, hər allocation-dan əvvəl canlı DXGI local budget-i yenidən oxuyur, upload/transient limitlərini ayrıca qoruyur və move-only RAII obyektləri ilə resurs buraxılanda istifadə sayğacını geri azaldır.
- Microsoft DXC vasitəsilə HLSL → DXIL kompilyasiyası və SHA-256 shader cache.
- Compile edilmiş vertex/pixel shader-lərdən D3D12 root signature və Graphics Pipeline State Object yaradılması.
- Həqiqi off-screen triangle draw: command queue, fence gözləməsi və GPU readback yoxlaması.
- VRAM büdcəsi üçün C++ unit testləri.

Allocator hazırda etibarlılıq üçün committed resource istifadə edir. Hələ placed-resource heap pooling, Xbox GPU virtual address virtualizasiyası və DXGI budget-change notification yoxdur.

## Build və test (Windows 10/11, Visual Studio 2022)

~~~powershell
cmake -S engine/native -B engine/native/build -A x64
cmake --build engine/native/build --config Release --parallel
ctest --test-dir engine/native/build -C Release --output-on-failure
.\engine\native\build\Release\nullvi-host.exe
.\engine\native\build\Release\nullvi-host.exe --resource-smoke
~~~

## Shader compile, pipeline və render testi

Microsoft DXC qurulmalı və dxc.exe PATH-də olmalıdır; yaxud NULLVI_DXC_PATH dəyişənində tam yolu göstər. Sonra bu əmrləri icra et:

~~~powershell
.\engine\nullvi\target\release\nullvi.exe compile-hlsl --source .\engine\native\shaders\diagnostic.hlsl --profile ps_6_0 --entry ps_main
.\engine\nullvi\target\release\nullvi.exe pipeline-smoke --source .\engine\native\shaders\diagnostic.hlsl
.\engine\nullvi\target\release\nullvi.exe render-smoke --source .\engine\native\shaders\diagnostic.hlsl
~~~

Sonuncu əmr 128×128 off-screen render target yaradır, üçbucaq çəkir, D3D12 fence tamamlanmasını gözləyir, texture-i CPU-ya qaytarır və clear olmayan pikselləri sayır. Bu, aktiv GPU-da öz HLSL → DXIL → D3D12 draw/readback zəncirimizi yoxlayır; GTA VI render-i deyil.

## Shader sərhədi

Bu modul yalnız özümüzün və ya istifadəçinin verdiyi HLSL source-u compile edir. Xbox-a məxsus shader container-ləri, RDNA 2 machine code-u və oyunun shader metadata-sını hələ parse/translate etmir. GTA VI üçün xüsusi shader translation hazırda pinned Vice-Tay/VIctory runtime tərəfindən edilir.

## RTX 3050 Ti üçün yaddaş siyasəti

Host 4 GiB VRAM-ın hamısını prosesi üçün əlçatan saymır; DXGI-nin dinamik local-memory budget göstəricisini əsas götürür. Shared memory ayrıca göstərilir və dedicated VRAM kimi hesablanmır. 24 GiB sistem RAM-ı 24 GiB VRAM demək deyil. Preflight aktiv adapterin Shader Model və Mesh Shader imkanlarını yoxlayır; tələb olunan capability yoxdursa oyun runtime-ını başlatmır.

## Hələ yazılmalı olan hissələr

- Xbox GDK/kernel import resolver və title loader.
- Oyunun Xbox GPU virtual-address və resource-heap uyğunluğu.
- RDNA 2/XG shader container parser və recompiler.
- Oyunun D3D12 command list, descriptor heap və fence virtualizasiyası.
- Audio, controller, storage və platform xidmətləri.
- Təkcə native host üzərindən end-to-end GTA VI launch.

Bunlar ayrıca böyük engineering mərhələləridir. Hazırda oyun üçün upstream compatibility runtime istifadə olunur; öz D3D12 host qatımız isə sonradan genişləndirib inteqrasiya edə biləcəyimiz real başlanğıcdır.
