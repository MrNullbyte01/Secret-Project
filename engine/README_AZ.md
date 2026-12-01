# NULL-VI Engine — quraşdırma və istifadə

NULL-VI iki ayrı qatdan ibarətdir:

1. **Öz native D3D12 host-umuz (engine/native)** — C++20 ilə yazılmış DXGI adapter seçimi, D3D12 device yaradılması, Shader Model/Mesh Shader capability probe, dinamik VRAM budget monitorinqi, 4 GB sinif kartlar üçün yaddaş siyasəti, SHA-256 cache-li DXC HLSL→DXIL compiler, Graphics PSO və off-screen draw/readback testi.
2. **Xbox uyğunluq runtime-ı (engine/vendor/vice-tay)** — Vice-Tay-ın cf15675e544645fe566e57f946ae4771a6378755 commit-inə bağlanmış recursive submodule. Xbox title loader, HLE, D3D12 uyğunluq qatı və oyuna məxsus shader translation hələ upstream VIctory/Vice-Tay kodudur. Rust supervisor iki hissəni build edir, GPU profilini seçir, shader/pipeline hazırlayır və RAM/VRAM telemetry yazır.

C++ host-un source-u bu repoda özümüz yazdığımız koddur. Vice-Tay və AnyXboxX yalnız açıq arxitektura nümunəsi kimi istifadə olunub. Third-party qeydləri engine/native/THIRD_PARTY_NOTICES.md faylındadır; submodule öz GPL lisenziyasını və tarixçəsini saxlayır.

## Windows 10/11 build

Visual Studio 2022 (Desktop development with C++ workload), CMake, Rust stable/MSVC və Git lazımdır.

~~~powershell
git clone --recurse-submodules -b null-vi-engine-3050ti https://github.com/MrNullbyte01/Secret-Project.git NULL-VI
Set-Location NULL-VI
cargo build --release --manifest-path .\engine\nullvi\Cargo.toml
.\engine\nullvi\target\release\nullvi.exe probe
.\engine\nullvi\target\release\nullvi.exe build
~~~

nullvi build əvvəlcə öz native C++/D3D12 host-umuzu, sonra tam pinned Vice-Tay Rust runtime-ını compile edir. Bütün GitHub Actions build/test addımları keçəndə Windows x64 executable-ləri artifact kimi yüklənir.

## Native shader compile, pipeline və render testləri

Microsoft DXC (DirectX Shader Compiler) PATH-də olmalıdır və ya NULLVI_DXC_PATH dəyişəni ilə göstərilməlidir. Bu üç əmri icra et:

~~~powershell
.\engine\nullvi\target\release\nullvi.exe compile-hlsl --source .\engine\native\shaders\diagnostic.hlsl --profile ps_6_0 --entry ps_main
.\engine\nullvi\target\release\nullvi.exe pipeline-smoke --source .\engine\native\shaders\diagnostic.hlsl
.\engine\nullvi\target\release\nullvi.exe render-smoke --source .\engine\native\shaders\diagnostic.hlsl
~~~

Render testi real D3D12 draw əmri göndərir, GPU fence-i gözləyir və readback texture-də clear olmayan pikselləri yoxlayır. Bu, öz shader və command submission zəncirimizin aktiv GPU-da işlədiyini yoxlayır; GTA VI render-i deyil və Xbox proprietary shader-lərini çevirmir.

## Oyunu hazırlamaq və başlatmaq

~~~powershell
.\engine\nullvi\target\release\nullvi.exe profile
.\engine\nullvi\target\release\nullvi.exe shaders --game "C:\path\to\game_scarlett_master.exe"
.\engine\nullvi\target\release\nullvi.exe preload --game "C:\path\to\game_scarlett_master.exe"
.\engine\nullvi\target\release\nullvi.exe run --game "C:\path\to\game_scarlett_master.exe"
~~~

run oyunu açmazdan əvvəl öz native DXGI/D3D12 preflight yoxlamamızı işlədir, aktiv GPU-nun Shader Model və Mesh Shader imkanlarını ölçür. Tələb olunan capability yoxdursa runtime başlamır. run --preload-shaders upstream shader translation və əvvəlki pipeline-ların warm-up prosesini əvvəlcədən edir. İlk real FPS ölçümündə frame generation söndürülür; runtime overlay-ində Render FPS və frametime-a baxmaq lazımdır.

## RTX 3050 Ti 4 GB limitləri

Bu, low-memory profilidir, oyunun mütləq işləyəcəyinə zəmanət deyil. DXGI local budget fiziki VRAM-dan aşağı ola bilər. Vice-Tay-in Series X test qeydləri təxminən 48 GiB Windows commit-dən bəhs edir və bir 4 GB kartda device-lost problemi qeyd edir. Bu cloud build sənin RTX 3050 Ti-də real benchmark aparmır. 30 FPS nəticəsi təsdiqlənməyib.

Pagefile Windows commit limitini artıra bilər, amma fiziki RAM/VRAM yaratmır; ağır paging performansı aşağı sala bilər. Layihə oyun EXE-sini, driver-i, registry-ni, hesabı, DRM-i və lisenziyanı dəyişmir.

## Hazırkı əhatə dairəsi

**Hazırdır:** vahid GPU command context (queue + resource-state tracker), fence ilə bağlı residency mark-ları və native queue smoke əmri.  native DXGI/D3D12 host bootstrap, adapter/VRAM telemetriyası, Shader Model/Mesh Shader capability probe, low-memory büdcə siyasəti, HLSL→DXIL compiler/cache, diagnostic Graphics PSO, off-screen draw/fence/readback testi, Rust supervisor, upstream runtime build inteqrasiyası, yaddaş CSV telemetry və shader/pipeline hazırlıq əmrləri.

**Tam clean-room Xbox emulatoru üçün hələ lazımdır:** Xbox kernel/GDK import uyğunluğu, title image loader, Xbox GPU virtual address/resource virtualizasiyası, Xbox/RDNA2 shader decoder və translator, command-list/descriptor/fence semantikası, audio/input/storage/platform servisləri və oyunun tam uyğunluq testi.

Native C++ source bu repoda özümüz yazılıb; Xbox uyğunluq runtime-ı isə pinned upstream Vice-Tay olaraq qalır.
