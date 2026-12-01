# NULL-VI Engine — quraşdırma və istifadə

NULL-VI hazırda Windows üçün native D3D12 host və uyğunluq araşdırması layihəsidir. Aktiv branch əsasən özümüz yazdığımız host infrastrukturu üzərində işləyir. Bu, tam Xbox emulatoru və ya GTA VI launcher-i deyil.

1. **Native D3D12 host (engine/native)** — C++20 DXGI/D3D12 device və queue kodu, Shader Model/Mesh Shader yoxlamaları, VRAM budget monitorinqi, low-memory siyasəti, resource/residency idarəetməsi, DXC HLSL→DXIL compiler/reflection, pipeline validation, guest GPU-VA mapping və daxili NVC1 host command processor.
2. **Runtime supervisor (engine/nullvi)** — Rust CLI, hardware profile və runtime-policy yoxlamaları.

Vice-Tay submodule-u aktiv GitHub Actions workflow-da checkout, build və ya bundle edilmir (`submodules: false`). Onu hazırda işlək Xbox runtime kimi təqdim etmək düzgün deyil. Native host-un C++ source-u bu repoda müstəqil yazılıb; third-party qeydləri engine/native/THIRD_PARTY_NOTICES.md faylındadır.

## Windows 10/11 build

Visual Studio 2022 (Desktop development with C++ workload), CMake, Rust stable/MSVC və Git lazımdır.

~~~powershell
git clone --branch null-vi-engine-3050ti https://github.com/MrNullbyte01/Secret-Project.git NULL-VI
Set-Location NULL-VI
cmake -S engine/native -B engine/native/build -A x64
cmake --build engine/native/build --config Release --parallel
ctest --test-dir engine/native/build -C Release --output-on-failure
cargo fmt --manifest-path engine/nullvi/Cargo.toml
cargo test --manifest-path engine/nullvi/Cargo.toml
cargo build --release --manifest-path engine/nullvi/Cargo.toml
~~~

Aktiv GitHub Actions workflow native D3D12 host-u build edir, native testləri işlədir, Rust supervisor-u formatlayır/test edir/build edir və Windows x64 artifact hazırlayır. Workflow submodule checkout-u söndürür; Xbox runtime build etmir və bundle-ə daxil etmir.

## Native shader compile, pipeline və render testləri

Microsoft DXC (DirectX Shader Compiler) PATH-də olmalıdır və ya NULLVI_DXC_PATH dəyişəni ilə göstərilməlidir. Bu üç əmri icra et:

~~~powershell
.\engine\nullvi\target\release\nullvi.exe compile-hlsl --source .\engine\native\shaders\diagnostic.hlsl --profile ps_6_0 --entry ps_main
.\engine\nullvi\target\release\nullvi.exe pipeline-smoke --source .\engine\native\shaders\diagnostic.hlsl
.\engine\nullvi\target\release\nullvi.exe render-smoke --source .\engine\native\shaders\diagnostic.hlsl
~~~

Render testi real D3D12 draw əmri göndərir, GPU fence-i gözləyir və readback texture-də clear olmayan pikselləri yoxlayır. Bu, öz shader və command submission zəncirimizin aktiv GPU-da işlədiyini yoxlayır; GTA VI render-i deyil və Xbox proprietary shader-lərini çevirmir.


## D3D12 debug və GPU validation

Host device yaradılmamışdan əvvəl Microsoft D3D12 Debug Layer-i aktiv edə bilər. Windows-da **Graphics Tools** optional feature quraşdır, sonra:

~~~powershell
$env:NULLVI_D3D12_DEBUG = "1"
.\engine\native\build\Release\nullvi-host.exe --queue-smoke
Remove-Item Env:NULLVI_D3D12_DEBUG
~~~

Daha dərin yoxlama üçün `NULLVI_GPU_VALIDATION=1` istifadə et. Bu parametr debug layer-i və synchronized command-queue validation-u da aktiv edir. CPU/GPU yükü xeyli artır; normal istifadə üçün deyil, bir diaqnostik run üçün nəzərdə tutulub:

~~~powershell
$env:NULLVI_GPU_VALIDATION = "1"
.\engine\native\build\Release\nullvi-host.exe --nvc1-upload-ring-smoke
Remove-Item Env:NULLVI_GPU_VALIDATION
~~~

Debug Layer aktiv olanda D3D12 InfoQueue corruption və error səviyyəli mesajlarda break təyin edir. Windows Graphics Tools mövcud deyilsə, proqram bunu açıq şəkildə bildirir.

`--resource-smoke` əmri committed default/upload/transient allocation-ların canlı ölçülərini və yenilənmiş local-memory planını göstərir. Həmçinin move-only allocation ownership və RAII-dən sonra ledger-in sıfırlanmasını yoxlayır.

Allocator indi eyni dinamik DXGI büdcəsi və move-only lifetime ledger-i altında multi-mip Texture2DArray və Texture3D resurslarını da yaradır. `--resource-smoke` array/volume allocation, yanlış texture parametrlərinin rəddi, canlı class counter-ləri və RAII release-ni yoxlayır.

## Hazırkı icra vəziyyəti

Native host oyun title loader-i deyil. NVC1 command stream resource mapping, command preflight, D3D12 copy/dispatch və queue-fence lifetime yoxlamaları üçün NULL-VI daxilində yaradılmış formatdır; Xbox packet decoder və ya oyunun uyğunluq sübutu deyil.

Build uğurla tamamlandıqdan sonra real D3D12 GPU-da aşağıdakı smoke test-i ayrıca işlətmək olar:

~~~powershell
.\engine\native\build\Release\nullvi-host.exe --nvc1-upload-ring-smoke
~~~

GitHub Actions GPU smoke testini RTX 3050 Ti-də icra etmir. Hardware testini yalnız real lokal nəticə alındıqdan sonra tamamlanmış saymaq olar.

## Native testləri bir əmrlə işə salmaq

Repo-nun root qovluğunda bütün əsas D3D12 smoke testlərini ardıcıl işlət:

~~~powershell
.\scripts\run-native-smokes.ps1
~~~

`-Build` parametrini əlavə etsən, script CMake configure/build, CTest və sonra native GPU smoke testlərini özü icra edəcək:

~~~powershell
.\scripts\run-native-smokes.ps1 -Build
~~~

Diaqnostika üçün `-DebugLayer` və ya `-GpuValidation` istifadə et. GPU Validation yüksək yük yaradır və Windows Graphics Tools tələb edir. Hər hansı test uğursuz olsa script dərhal dayanır. Bu testlərin keçməsi Xbox və ya GTA VI uyğunluğunu sübut etmir.

## RTX 3050 Ti 4 GB limitləri

Bu, low-memory profilidir, oyunun mütləq işləyəcəyinə zəmanət deyil. DXGI local budget fiziki VRAM-dan aşağı ola bilər. Vice-Tay-in Series X test qeydləri təxminən 48 GiB Windows commit-dən bəhs edir və bir 4 GB kartda device-lost problemi qeyd edir. Bu cloud build sənin RTX 3050 Ti-də real benchmark aparmır. 30 FPS nəticəsi təsdiqlənməyib.

Pagefile Windows commit limitini artıra bilər, amma fiziki RAM/VRAM yaratmır; ağır paging performansı aşağı sala bilər. Layihə oyun EXE-sini, driver-i, registry-ni, hesabı, DRM-i və lisenziyanı dəyişmir.

## Hazırkı əhatə dairəsi

**Host tərəfində hazır olanlar:** native DXGI/D3D12 bootstrap, adapter və VRAM budget telemetriyası, mövcud istifadədən azaldılan kumulyativ 75% GPU safety cap-li low-memory siyasəti, buffer, Texture2DArray və Texture3D üçün committed/placed resource allocator, class üzrə canlı allocation telemetry, resource deferred release, queue/fence abstraksiyaları, multi-queue fence-safe residency, queue tərəfindən yoxlanan placed-resource və guest GPU-VA retirement, resource-state tracking, fence ilə idarə olunan upload ring və atomik batch retirement, daxili NVC1 command parser/preflight/copy/dispatch, descriptor/pipeline validation, DXC shader compile/reflection, istəyə bağlı D3D12 debug/GPU validation və Rust profile/runtime-policy testləri.

**Müstəqil Xbox runtime kimi hələ hazır deyil:** Xbox kernel/GDK import uyğunluğu, proprietary title image loader, tam Xbox GPU-VA/resource semantikası, Xbox shader-container/RDNA2 shader decoder və translator, Xbox command-list/descriptor/fence semantikası, audio/input/storage/platform servisləri və title səviyyəli uyğunluq testləri.

Hazırkı CI Windows runner-də compilation və konfiqurasiya edilmiş CPU/Rust testlərini təsdiqləyir. RTX 3050 Ti-də real icranı və GTA VI uyğunluğunu sübut etmir.

## İlk game build analizi

Runtime supervisor-da read-only PE inspector əlavə edilib:

~~~powershell
cargo run --manifest-path engine/nullvi/Cargo.toml -- inspect-pe --game "D:\Games\GTA6\game_scarlett_master.exe" --json > .\game_pe_report.json
~~~

Port mərhələsinin sərhədləri üçün [engine/guest/README_AZ.md](guest/README_AZ.md) faylına bax. Bu əmr executable formatını analiz edir; hələ loader və GTA VI launch mexanizmi deyil.
