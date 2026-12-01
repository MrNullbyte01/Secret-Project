# NULL-VI Native D3D12 Host

**Status: 0.4.0 — öz yazdığımız native qrafika qatıdır. Hələ tam Xbox emulatoru və ya GTA VI compatibility runtime deyil.**

Bu modul NULL-VI layihəsinin öz C++/D3D12 kodudur. O, engine/vendor/vice-tay daxilindəki Xbox uyğunluq runtime-ından ayrıdır.

## Hazırda implementasiya olunan hissələr

- DXGI adapterlərinin aşkarlanması; yüksək performanslı adapter və NVIDIA üstünlüyü.
- D3D12 device yaradılması və faktiki Shader Model 6.6 / Mesh Shader Tier 1 capability probe.
- DXGI local/non-local memory budget və cari istifadənin oxunması.
- 4 GB VRAM sinfi üçün dinamik yaddaş siyasəti: local budget-in 25%-i ehtiyat saxlanılır, cari boş budget-in maksimum 85%-i istifadə planına daxil edilir, upload limiti 256 MiB, transient limiti 384 MiB.
- D3D12 committed-resource allocator: buffer və 2D texture yaradır, hər allocation-dan əvvəl canlı DXGI local budget-i yenidən oxuyur və RAII ilə resurs buraxılmasını izləyir.
- 32 MiB-lıq təkrar istifadə edilən D3D12 default heap arena: aligned placed buffer/texture yaradır, boş sahələri izləyir və resurs buraxılanda birləşdirir.
- Guest GPU virtual address xəritəsi: guest ünvanlarını host D3D12 buffer GPU VA-sına çevirir; overlap, overflow və sərhəddən kənar girişləri rədd edir.
- Generation-tracked D3D12 descriptor heap arena: SRV, UAV, CBV, Sampler, RTV və DSV yazılması; CBV alignment/ölçü yoxlaması; yanlış heap allocation istifadəsinin rəddi; RAII ilə slotların təkrar istifadəsi. SRV/UAV/RTV/DSV allocation-ları backing `ID3D12Resource` obyektinə COM istinadı saxlayır; resource-aware CBV overload-u da GPU VA diapazonunu backing buffer-a görə yoxlayır və resource istinadını saxlayır. `retireAfter()` bu istinadları fence tamamlanana qədər pending release-də qoruyur. CBV/SRV/UAV və Sampler heap-ləri shader-visible, RTV/DSV heap-ləri CPU-only işləyir.
- NULL-VI guest descriptor wire ABI (32-byte, versioned, little-endian): parser, resource-ID registry, buffer sərhəd yoxlaması və host D3D12 buffer/Texture2D SRV/UAV descriptor-lərinə çevirmə. Bu bizim daxili körpü formatımızdır, reverse-engineered Xbox descriptor formatı deyil.
- Qeydiyyata alınmış `ID3D12Pageable` obyektləri üçün host D3D12 residency manager: canlı DXGI local-memory budget, təhlükəsizlik limiti, priority/LRU eviction və fence tamamlanana qədər resursun qorunması.
- 64 KiB D3D12 tiled-resource manager: reserved bir-mipli 2D texture yaradır, məhdud fiziki tile heap idarə edir, `UpdateTileMappings` ilə tile-ları map/unmap edir, `CopyTiles` upload/readback dəstəkləyir və fiziki slotları yalnız mapping queue fence-i tamamlanandan sonra təkrar istifadə edir. Tile heap-i host residency manager-ə də qeydiyyata vermək mümkündür.
- Microsoft DXC vasitəsilə HLSL → DXIL kompilyasiyası və SHA-256 shader cache.
- D3D12 root signature və Graphics Pipeline State Object yaradılması.
- Hər subresource üçün D3D12 resource-state tracker: qeydiyyatlı resursları COM istinadı ilə saxlayır, yalnız state fərqli olduqda transition barrier yaradır, qarışıq subresource state-lərini ayrıca idarə edir və resource-specific/global UAV barrier dəstəkləyir.
State tracker barrier qeydiyyatı zamanı CPU tərəfindəki state-i yeniləyir; eyni resursa toxunan command list-lər eyni ardıcıllıqla submit edilməlidir. Tracker ayrı command queue-ları avtomatik sinxronlaşdırmır. Queue-lar arasında istifadə üçün caller açıq `Signal`/`Wait` fence handoff etməlidir; eyni resurs üçün paralel command-list qeydiyyatı avtomatik sinxronizasiya sayılmır.
- Qarışıq Texture2D view batch translator: SRV/UAV guest descriptor-larını slot ayırmazdan əvvəl yoxlayır, sonra hamısını bir bitişik shader-visible descriptor intervalına yazır və hər backing resource üçün COM istinadı saxlayır.
- Həqiqi off-screen triangle draw: command queue, fence və GPU readback yoxlaması.
- Yaddaş siyasəti üçün C++ unit testləri.

Placed heap hazırda məhdud ilkin arena-dır, tam Xbox memory manager deyil. GPU command-ləri resursdan istifadə etməyi bitirmədən həmin resursu buraxmaq olmaz. Guest GPU VA xəritəsi hələ yalnız buffer resurslarını çevirən ilkin mexanizmdir; Xbox page-table və residency emulyasiyası deyil. Descriptor arena yalnız host D3D12 slotlarını ayırır; Xbox descriptor formatını parse edib məzmunu çevirmir. Guest descriptor wire ABI NULL-VI-nin öz versiyalı buffer-view formatıdır; Xbox/XG descriptor byte-ları deyil. Translator buffer SRV/UAV, həmçinin tək-slice, MSAA olmayan 2D texture SRV/UAV dəstəkləyir. Texture array, 3D texture, sampler/CBV/RTV/DSV guest formatları və real Xbox descriptor decoding hələ sonrakı mərhələlərdir. Bu residency manager yalnız qeydiyyata alınmış host D3D12 obyektlərini idarə edir; Xbox guest paging və page-table emulyasiyası deyil. `MakeResident`/`Evict` sinxrondur. Caller hər GPU submission-dan sonra fence-i qeyd etməlidir; ilkin versiya hər obyekt üçün eyni anda yalnız bir queue fence izləyir. Aliasing barrier, bir neçə queue üçün paralel fence dəsti, çoxsaylı heap pool, avtomatik budget-change bildirişləri və Xbox-a məxsus paging semantikası hələ yoxdur. Tiled-resource manager hazırda yalnız standart (packed olmayan), bir-mipli, bir-slice 2D texture və tiled support bildirən formatları dəstəkləyir. Mip tail, texture array, 3D texture, Xbox tile swizzle, oyun page-table-ları və avtomatik streaming siyasəti hələ yoxdur. Mapping update-ləri və texture istifadəsi eyni DIRECT queue-da sıralanmalı, yaxud caller tərəfindən xaricdən sinxronlaşdırılmalıdır. CopyTiles ətrafında COPY_SOURCE/COPY_DEST state barrier-lərini caller özü etməlidir. Tier 1 adapterlərində NULL-mapped tile-a müraciət etmək olmaz; yeni map edilmiş tile-a data upload edilənə qədər məzmun müəyyən deyil.

## Build və test (Windows 10/11, Visual Studio 2022)

~~~powershell
cmake -S engine/native -B engine/native/build -A x64
cmake --build engine/native/build --config Release --parallel
ctest --test-dir engine/native/build -C Release --output-on-failure
.\engine\native\build\Release\nullvi-host.exe
.\engine\native\build\Release\nullvi-host.exe --resource-smoke
.\engine\native\build\Release\nullvi-host.exe --heap-smoke
.\engine\native\build\Release\nullvi-host.exe --va-smoke
.\engine\native\build\Release\nullvi-host.exe --descriptor-smoke
.\engine\native\build\Release\nullvi-host.exe --guest-descriptor-smoke
.\engine\native\build\Release\nullvi-host.exe --descriptor-deferred-smoke
.\engine\native\build\Release\nullvi-host.exe --deferred-release-smoke
.\engine\native\build\Release\nullvi-host.exe --texture-uav-compute-smoke
.\engine\native\build\Release\nullvi-host.exe --buffer-uav-compute-smoke
~~~


### D3D12 tiled texture və 64 KiB tile streaming
Tiled smoke test reserved texture-ı `GuestDescriptorTable`-a qeydiyyata alır və daxili `NVD1` descriptor-dan host D3D12 Texture2D SRV yaradır. `--guest-descriptor-smoke` ayrıca buffer SRV/UAV və Texture2D SRV/UAV descriptor-larını yaradır; UAV flag-i olmayan texture və resursdan kənar UAV mip slice rədd edilməlidir.

### NVC1 üzərindən Structured-buffer UAV compute

`--buffer-uav-compute-smoke` 1,024 elementli structured UAV buffer yaradır, NVD1 buffer descriptor-ını translate edir, compute PSO/table-ı `GuestCommandProcessor`-ə qeydiyyatdan keçirir və NVC1 `Dispatch` packet-i yazır. Shader deterministik uint32 ardıcıllığı yazır; host UAV barrier tətbiq edir, buffer-i readback-ə köçürür və queue fence-dən sonra hər elementi yoxlayır. Bu, Texture2D əvəzinə buffer descriptor istifadə edən ilk end-to-end NVC1 compute dispatch-dir. Bu hələ NULL-VI host ABI-dir; Xbox packet-lərini və GTA VI shader metadata-sını decode etmir.

### Texture2D UAV compute dispatch və readback

`--texture-uav-compute-smoke` `engine/native/shaders/texture_uav_fill.hlsl` faylını DXC ilə compile edir və 1–64 descriptor aralığını dəstəkləyən compute PSO yaradır. Batch translator bütün descriptor və resource-ları heap slotu ayırmazdan əvvəl yoxlayır, sonra heap-dən atomik bitişik interval götürür. Smoke heap-i qəsdən parçalayır, mümkün olmayan iki-slotlu intervalın heç bir sayğacı dəyişmədən rədd edildiyini yoxlayır, sonra aralıq slotu boşaldıb batch allocation-u təsdiqləyir. Smoke üç 128×128 RGBA8 texture istifadə edir. Birinci compute dispatch artıq NVC1 `Dispatch` packet-i kimi kodlanır və `GuestCommandProcessor` tərəfindən icra olunur; qeydiyyatlı pipeline binding PSO, root signature, shader-visible descriptor heap və bitişik UAV cədvəlini təmin edir. Sonrakı qarışıq SRV/UAV compute pass və graphics sampling pass hələ birbaşa D3D12 çağırışlarıdır. İkinci PSO qarışıq SRV/UAV cədvəlindən istifadə edir: birinci texture-ı SRV kimi oxuyur, ikinciyə UAV kimi yazır. Üçüncü graphics pass compute nəticəsi olan ikinci texture-ı pixel shader-də SRV kimi oxuyur və fullscreen triangle vasitəsilə off-screen render target-a çəkir. Resource-state tracker UAV → NON_PIXEL_SHADER_RESOURCE və PIXEL_SHADER_RESOURCE → COPY_SOURCE keçidlərini, həmçinin UAV write-after-write ardıcıllığını idarə edir. Üç output-un hamısı readback edilir və cəmi 49,152 pixel yoxlanılır: ilkin gradient, compute pass-in çevrilmiş nəticəsi və graphics sampling nəticəsi. Probe descriptor ardıcıllığını yoxlayır və backing resource istinadlarını saxlayır. Başqa working directory-dən başladıqda compute fill shader yolunu ikinci arqument kimi vermək olar; onunla yanaşı SRV/UAV və pixel-sampling shader faylları da eyni qovluqda qalmalıdır. Bu native D3D12 compute-to-graphics pipeline smoke testidir; Xbox shader translator və ya GTA VI asset yolu deyil. CI yalnız kodu compile edir, GPU smoke-u icra etmir. Testi DXC quraşdırılmış Windows adapterində işə salmaq lazımdır. Descriptor translator hər view yaradılmazdan əvvəl typed UAV store dəstəyini yoxlayır.

`TiledResourceManager` əvvəlcə `TiledResourcesTier` və formatın `D3D12_FORMAT_SUPPORT2_TILED` imkanını yoxlayır. Birinci versiya yalnız standart (packed olmayan), bir-mipli, bir-slice 2D texture-ları dəstəkləyir. Reserved texture virtual sahə tutur, fiziki yaddaş isə məhdud default-heap tile pool-dan ayrılır. `mapTile`/`unmapTile` tək tile, `mapTileRect`/`unmapTileRect` isə düzbucaqlı region üçün bir `UpdateTileMappings` çağırışı edir. Regionun fiziki tile indeksləri ardıcıl olmasa da, manager hər slotu ayrıca heap range kimi ötürür. Fiziki slot fence tamamlanana qədər pending siyahıda saxlanılır. `copyTileFromBuffer`/`copyTileToBuffer` tək 64 KiB tile, `copyTileRectFromBuffer`/`copyTileRectToBuffer` isə düzbucaqlı region üçün bir `CopyTiles` çağırır. Resource state keçidlərini caller etməlidir: upload üçün texture COPY_DEST, buffer COPY_SOURCE; readback üçün texture COPY_SOURCE, buffer COPY_DEST olmalıdır. Manager-ə verilən DIRECT queue texture-dan istifadə edən command-ləri də sıralamalıdır; əks halda xarici sinxronizasiya tələb olunur.

Hər map edilmiş logical tile üçün priority, LRU istifadə vaxtı və manager-in DIRECT queue fence dəyəri saxlanılır. Tile-a daxil ola biləcək hər submission-dan sonra `signalQueueWork()` ilə alınmış fence dəyərini `markTileUsed(textureId,x,y,fenceValue)`-ə ötürmək lazımdır. `setTilePriority()` numeric əhəmiyyət təyin edir (kiçik rəqəm daha tez boşaldıla bilər); prioritetin dəyişməsi LRU vaxtını yeniləmir. `evictLeastRecentlyUsed(textureId,maxTiles,maximumPriority)` həmin texture daxilində əvvəl aşağı prioritetli, sonra daha köhnə istifadə olunmuş tile-ları seçir və son istifadə fence-i tamamlanmamış tile-ı evict etmir. Eviction NULL mapping əməliyyatı göndərir; fiziki slot yalnız qaytarılan mapping fence tamamlandıqdan sonra təkrar istifadə olunur. `evictLeastRecentlyUsed(maxTiles,maximumPriority)` overload-u eyni seçimi bütün qeydiyyatlı texture-lar üzrə aparır. D3D12 `UpdateTileMappings` hər çağırışda yalnız bir resource qəbul etdiyinə görə manager seçilmiş tile-ları texture ID üzrə qruplaşdırır, hər resource üçün bir NULL-mapping update göndərir və bütün eviction-ları bir ümumi fence ilə qoruyur. Hər iki overload caller tərəfindən açıq çağırılır; avtomatik Xbox paging siyasəti deyil. Evict edilmiş logical tile-a yeni GPU müraciəti göndərilməməlidir.

`--tiled-resource-smoke` reserved 512×512 RGBA8 texture yaradır, bir çağırışla 2×1 tile region map edir, single və rectangle `CopyTiles` ilə 128 KiB data upload/readback edir və hər byte-ı müqayisə edir. Overlap və natamam batch-unmap rəddini, fence-dən sonra tile-slot təkrar istifadəsini (batch unmap daxil), texture silinməsini və tile heap eviction/yenidən residency mərhələsini də yoxlayır. Bu GPU testi tiled resources və seçilmiş formatı dəstəkləyən Windows adapter/driver tələb edir. GTA VI texture datalarını yükləmir və Xbox-a məxsus texture layout implementasiyası deyil.

### D3D12 residency manager

`ResidencyManager` qeydiyyata alınmış `ID3D12Pageable` obyektlərini və allocation ölçülərini izləyir. `PlacedHeapArena::pageableHeap()` placed-resource allocator-un backing D3D12 heap-ini residency manager-ə qeydiyyata verməyə imkan yaradır. `makeResident()` DXGI local-memory budget göstəricisini yenidən oxuyur, təhlükəsizlik ehtiyatını saxlayır və tələb olunan yaddaşa yer açmaq üçün aşağı prioritetli/uzun müddət istifadə olunmayan qeydiyyatlı obyektləri `Evict` edir. `markUsed(id, fence, value)` son queue fence dəyərini qeyd edir; fence tamamlanmadan obyekt eviction edilə bilməz. `--residency-smoke` testi 8 MiB placed heap üzərində in-flight resursun qorunduğunu, fence tamamlandıqdan sonra eviction və yenidən `MakeResident` oluna bildiyini yoxlayır. Test CPU ilə siqnallaşdırılmış fence istifadə edir və oyun workload-u deyil. Caller hər GPU submission-u qeyd etməli və queue-lar arasında fence dəyişməsini ardıcıl etməlidir; manager GPU istifadəsini avtomatik təxmin etmir.

### Guest GPU VA və fence ilə gecikdirilmiş resurs boşaltma

`GpuVirtualAddressSpace::unmapAndRetire()` guest mapping-in verilən placed allocation-a aid olduğunu yoxlayır, mapping-i silir və allocation-u fence tamamlanana qədər saxlanmağa göndərir. Caller həmin mapping üçün yeni GPU submission-ları dayandırmalı, fence-i isə son GPU istifadəsindən sonra siqnallaşdırmalıdır. `--va-deferred-release-smoke` testi unmap-dən sonra ünvanın resolve edilmədiyini, fence tamamlanana qədər heap sahəsinin ayrılmadığını və tamamlandıqdan sonra qaytarıldığını yoxlayır. Bu, CPU ilə siqnallaşdırılan fence lifecycle testidir, real guest GPU workload deyil.

### Fence ilə gecikdirilmiş resurs boşaltma

`PlacedAllocation::retireAfter(fence, value)` D3D12 resursunu və heap sahəsini fence tamamlanana qədər saxlayır. Tamamlanmış sahələri qaytarmaq üçün vaxtaşırı `PlacedHeapArena::collectCompleted()` çağırılmalıdır. Son GPU istifadəsindən sonra fence siqnalını vermək caller-in məsuliyyətidir. `reset()` dərhal boşaldır və yalnız GPU artıq resursa müraciət etməyəndə təhlükəsizdir. Device-removed sentinel alınarsa, sahə təkrar istifadəyə verilmir.

## Shader compile, pipeline və render testi

Microsoft DXC qurulmalı və dxc.exe PATH-də olmalıdır; yaxud NULLVI_DXC_PATH dəyişənində tam yolu göstər:

~~~powershell
.\engine\nullvi\target\release\nullvi.exe compile-hlsl --source .\engine\native\shaders\diagnostic.hlsl --profile ps_6_0 --entry ps_main
.\engine\nullvi\target\release\nullvi.exe pipeline-smoke --source .\engine\native\shaders\diagnostic.hlsl
.\engine\nullvi\target\release\nullvi.exe render-smoke --source .\engine\native\shaders\diagnostic.hlsl
~~~

Bu testlər öz HLSL → DXIL → D3D12 zəncirimizi yoxlayır, GTA VI-nı render etmir və Xbox proprietary shader-lərini çevirmir.


### NULL-VI guest descriptor wire format (v1)

32-byte little-endian daxili NULL-VI ABI-dir, Xbox/XG byte layout-u deyil:

| Offset | Ölçü | Sahə |
|---:|---:|---|
| 0 | 4 | `NVD1` magic |
| 4 | 2 | Version (`1`) |
| 6 | 1 | Kind (`1` SRV buffer, `2` UAV buffer, `3` SRV 2D texture, `4` UAV 2D texture) |
| 7 | 1 | Dimension (`1` buffer, `2` 2D texture) |
| 8 | 4 | Buffer üçün format (`0` structured, `1` R32 float, `2` R32 uint, `3` R32 sint, `4` R16 float, `5` R16 uint, `6` R8 uint); texture üçün qeydiyyatlı resursla eyni `DXGI_FORMAT` |
| 12 | 4 | Qeydiyyatdan keçmiş resource ID |
| 16 | 4 | Buffer üçün First element; texture üçün most detailed mip |
| 20 | 4 | Buffer üçün Element count; texture üçün mip count |
| 24 | 4 | Buffer üçün structure stride (typed formatlarda sıfır); texture üçün plane slice (hazırda yalnız sıfır) |
| 28 | 4 | Reserved; sıfır olmalıdır |

Buffer SRV/UAV view-ları faktiki D3D12 buffer ölçüsünə görə yoxlanılır; buffer UAV üçün `ALLOW_UNORDERED_ACCESS` tələb olunur. Texture SRV/UAV view-ları tək-slice, MSAA olmayan 2D texture qəbul edir və descriptor formatı qeydiyyatlı resursun formatı ilə tam eyni olmalıdır. SRV `DENY_SHADER_RESOURCE` ilə yaradılmış resursu rədd edir; UAV üçün `ALLOW_UNORDERED_ACCESS`, düzgün mip slice və adapterdə typed 2D UAV store dəstəyi tələb olunur. SRV mip diapazonu seçir, UAV isə yalnız bir mip seçir. Bu, reserved tiled texture üçün host view yarada bilər, amma Xbox/XG texture descriptor-lərini decode etmir və Xbox tile swizzle emulyasiyası deyil.

## RTX 3050 Ti yaddaş siyasəti

Host 4 GiB VRAM-ın hamısını proses üçün əlçatan saymır; DXGI-nin dinamik local-memory budget göstəricisini əsas götürür. Shared memory ayrıca göstərilir və dedicated VRAM kimi hesablanmır. 24 GiB sistem RAM-ı 24 GiB VRAM demək deyil.

## Hələ yazılmalı olan hissələr

- Xbox GDK/kernel import resolver və title loader.
- Oyunun Xbox GPU virtual-address və resource-heap uyğunluğu.
- RDNA 2/XG shader container parser və recompiler.
- Oyunun D3D12 command list, descriptor heap və fence virtualizasiyası.
- Audio, controller, storage və platform xidmətləri.
- Təkcə native host üzərindən end-to-end GTA VI launch.

Hazırda oyun üçün upstream compatibility runtime istifadə olunur; öz D3D12 host qatımız isə sonradan inteqrasiya edə biləcəyimiz real başlanğıcdır.


### Fence ilə gecikdirilmiş descriptor slot boşaltma

`DescriptorAllocation` SRV/UAV/RTV/DSV helper-ləri ilə yazılmış backing resource-a avtomatik COM istinadı saxlayır. `retireAfter(fence, value)` həmin istinadı descriptor slotu ilə birlikdə pending release-ə köçürür; `collectCompleted()` yalnız fence tamamlandıqdan sonra ikisini də buraxır. `reset()` dərhal release edir və yalnız descriptor artıq GPU tərəfindən istifadə edilməyəndə təhlükəsizdir. Address-only CBV overload-u və sampler helper-i backing resource qəbul etmir; onların istinad etdiyi yaddaş/obyektin ömrünə caller cavabdehdir. Backing buffer məlumdursa, resource-aware CBV overload-undan istifadə et. `--descriptor-deferred-smoke` ilkin resource istinadını buraxır, descriptor-un fence-dən əvvəl və pending fence dövründə resource-u saxladığını, sonra slotun qaytarıldığını və generation dəyərinin dəyişdiyini yoxlayır. Bu GPU workload deyil, CPU ilə siqnallaşdırılan fence lifecycle testidir.

### D3D12 queue submission timeline

`GpuQueue` command queue, fence və auto-reset event-i idarə edir. `submit()` boş olmayan command-list batch-ini yoxlayır, `ExecuteCommandLists` və `Signal` əməliyyatlarını eyni queue sırası ilə qoruyur və həmin submission üçün artan fence dəyəri qaytarır. `wait()`, `completedValue()` və `isComplete()` tamamlanmanı yoxlayır, D3D12 device-removed fence sentinel vəziyyətini aşkarlayır. Queue submission və event wait ayrıca mutex ilə qorunur. Bu, host queue primitividir; Xbox queue packet-lərini çevirmir, multi-queue ownership transfer-i və upstream runtime synchronization modelini əvəz etmir.


### Məhdud vaxtlı queue fence gözləməsi

`GpuQueue::wait(value, timeoutMs)` standart olaraq maksimum 30 saniyə gözləyir; istəyə görə `INFINITE` verilə bilər. Hər event siqnalından sonra faktiki fence dəyərini yenidən yoxlayır və lazım gələrsə event qeydiyyatını təzələyir. Bu, əvvəlki timeout-dan sonra gecikmiş auto-reset event siqnalının növbəti fence tamamlanması kimi səhv qəbul edilməsinin qarşısını alır. Funksiya yalnız tələb olunan fence dəyəri tamamlandıqda qayıdır; timeout, device removal və ya Win32 xətasında exception verir.


### Command Context ilə əlaqəli descriptor retirement

`GpuCommandContext::retireDescriptor(allocation, fenceValue)` yalnız həmin context tərəfindən submit edilmiş, sıfırdan fərqli fence dəyərini qəbul edir və descriptor allocation-un deferred-release mexanizminə context-in öz queue fence-ini ötürür. Beləliklə descriptor-u başqa queue timeline-ına səhv bağlamaq mümkün olmur. `--queue-smoke` testi artıq submit edilməmiş fence-in rədd edilməsini və allocation-un saxlanmasını, düzgün submission-dan sonra descriptor slotunun pending qalmasını, yalnız fence tamamlandıqdan sonra slotun geri qaytarılmasını yoxlayır. Bu host lifecycle testidir; Xbox descriptor packet-lərini və guest queue semantikasını emulyasiya etmir.

### Tiled resource üçün Command Context ilə ortaq fence timeline

TiledResourceManager constructor-u artıq optional GpuQueue pointer qəbul edir. context.queue() və həmin queue-ya məxsus native ID3D12CommandQueue pointer ötürüldükdə tile mapping əməliyyatları ayrıca fence yaratmır, GpuCommandContext-in eyni fence timeline-ından istifadə edir. Manager native queue/fence COM reference-lərini saxlayır, amma GpuQueue pointer non-owning pointer-dır: GpuCommandContext manager-dən daha uzun yaşamalıdır. GpuQueue::signal() queue-da əvvəl enqueue edilmiş işlərdən sonra fence nöqtəsi əlavə edir və eyni artan timeline-ı davam etdirir. Shared rejimdə markTileUsed() adi GpuCommandContext::submit() nəticəsi daxil olmaqla həmin queue ilə submit edilmiş fence dəyərini qəbul edir. GpuCommandContext::markTileUse() isə fence-in məhz həmin context tərəfindən submit edildiyini əlavə yoxlayır və tile istifadəsini manager-ə ötürür. Optional pointer verilmədikdə əvvəlki constructor davranışı dəyişmir. Xarici queue submission-larını UpdateTileMappings çağırışları ilə paralel/interleaved göndərməyin; mapping update və command submission caller tərəfindən ardıcıllaşdırılmalıdır. Tiled texture istifadəsi də eyni DIRECT queue-da sıralanmalıdır. Bu dəyişiklik host fence idarəetməsini birləşdirir; Xbox guest queue packet-lərini və paging semantikasını implementasiya etmir.

### NVC1 Guest Command Stream parser

NULL-VI artıq öz daxili NVC1 command-stream ABI-sini müəyyən edir; bu format Xbox command-buffer formatı deyil. 16 baytlıq header magic/version/header-size/command-count/payload-size sahələrini daşıyır. Hər 24 baytlıq packet NOP, bütün subresource-lar üçün BarrierAll, host compute Dispatch, CopyBuffer və CopyBufferVa əmrlərini qəbul edir. CopyBuffer qeydiyyatlı resource ID və 32-bit offset-lərdən istifadə edir; CopyBufferVa isə source və destination üçün 64-bit guest virtual address və byte sayı daşıyır. Parser naməlum opcode/flag-ləri, səhv ölçüləri, artıq və ya kəsilmiş məlumatı, sıfır ünvan/ID və overflow diapazonlarını rədd edir. CTest-də parser üçün ayrıca test hədəfi yaradılıb. NVC1 NULL-VI-yə məxsus host ABI-dir, Xbox packet formatı deyil.

### NVC1 host command processor

GuestCommandProcessor decode edilmiş NVC1 guest resource ID-lərini host ID3D12Resource obyektlərinə xəritələyir. BarrierAll əmri yazılmamışdan əvvəl bütün stream preflight olunur: hər resource ID mövcud olmalı və packet-dəki before-state ResourceStateTracker-dəki cari state ilə uyğun gəlməlidir. D3D12 transition barrier-ləri yalnız bütün əmrlər yoxlamadan keçəndən sonra qeyd edilir; beləliklə sonrakı səhv packet stream-in əvvəlki hissəsinin qismən yazılmasına səbəb olmur. Queue submit və command-list lifetime caller tərəfindən idarə olunur. Bu yalnız daxili NVC1 formatını icra edir; Xbox packet decoding və real oyun əmrlərinin semantikası hələ implementasiya edilməyib. Prosessor `GpuVirtualAddressSpace` üzərindən guest buffer ünvanını açıq şəkildə map/resolve etməyə imkan verir; mapping qaldığı müddətdə resource unregister edilmir. Placed allocation üçün unmap əməliyyatı fence-dən sonra boşaltma ilə də birləşdirilə bilər. `CopyBufferVa` hər iki 64-bit guest ünvanı bu mapping üzərindən resolve edir, backing resource-ları saxlayır, mapping sərhədlərini və COPY_SOURCE/COPY_DEST state-lərini yoxlayır, eyni resource-a copy-ni rədd edir və çevrilmiş resource offset-ləri ilə `CopyBufferRegion` qeyd edir. Bu host ünvan çevirmə mexanizmidir, Xbox page-table və ya Xbox GPUVA emulyasiyası deyil.

### NVC1 CopyBuffer və CopyBufferVa icrası

`CopyBuffer` source resource ID, destination resource ID, source offset, destination offset və byte sayını daşıyır. Parser sıfır/equal resource ID, sıfır byte sayı və 32-bit offset overflow hallarını rədd edir. Command processor hər iki resource-un qeydiyyatda olmasını, buffer olmasını, ölçü sərhədlərini və `COPY_SOURCE`/`COPY_DEST` state-lərini yoxlayır, sonra `ID3D12GraphicsCommandList::CopyBufferRegion` qeyd edir. `--nvc1-copy-smoke` deterministik 4 KiB pattern-i upload edir, source/destination buffer-ləri fərqli 64-bit guest VA-lara map edir, NVC1 processor vasitəsilə `CopyBufferVa` packet-i icra edir, əvvəl destination mapping sərhədini keçən diapazonun rədd edildiyini yoxlayır, sonra destination-u readback edib hər byte-ı müqayisə edir. Bu host D3D12 copy primitive-dir, Xbox packet semantikası deyil.

`CopyBufferVa` packet dword-larını source VA low/high, destination VA low/high və byte sayı kimi istifadə edir. Processor ünvanları `GpuVirtualAddressSpace` ilə resolve edir; mapping sərhədini keçən giriş rədd edilir. Hazırda D3D12 copy region-larının üst-üstə düşməsi riskinə görə eyni resource-a copy qadağandır.

### NVC1 compute Dispatch

NVC1 packet ölçüsü 24 bayta qaldırılıb və `Dispatch` opcode-u əlavə edilib. Packet pipeline ID və X/Y/Z thread-group ölçülərini daşıyır; parser sıfır ID/ölçüləri və hər ox üzrə 65535-dən böyük dispatch ölçülərini rədd edir. `GuestCommandProcessor` compute pipeline ID-ni D3D12 PSO, root signature, shader-visible CBV/SRV/UAV descriptor heap və GPU descriptor-table handle ilə əlaqələndirir. Dispatch əmri `SetDescriptorHeaps`, `SetComputeRootSignature`, `SetPipelineState`, `SetComputeRootDescriptorTable(0)` və `Dispatch` çağırışlarına çevrilir. Bu qeydiyyat yolu root parameter 0-ın descriptor table olmasını tələb edir. Descriptor məzmununun və resursların GPU istifadəsi müddətində saxlanması, state barrier-ləri və queue submit çağırışları hələ caller-in məsuliyyətindədir. Bu, daxili NVC1 formatıdır, Xbox GPU packet decoding deyil.


Structured-buffer UAV smoke testi descriptor-i xəritələnmiş qonaq GPU virtual ünvanı üzərindən həll edir, bütün element diapazonunun mapping daxilində qalmasını yoxlayır və sərhədi aşan müraciəti descriptor ayırmadan rədd edir. Tərcümə olunmuş view host D3D12 buffer-ə yönəlir; NVD1 NULL-VI daxili host ABI-sidir, Xbox descriptor formatı deyil.


Buffer descriptor cədvəlləri: `GuestDescriptorTable::createBufferViewTable()` 1–64 NVD1 buffer SRV/UAV descriptor-ını bir fiziki ardıcıl, shader-visible CBV/SRV/UAV diapazonuna çevirir. Descriptor slotları ayrılmamışdan əvvəl bütün resource ID, buffer ölçüsü, element diapazonu, stride/format və UAV flag yoxlanılır. Bu, daxili host descriptor cədvəli alətidir; Xbox descriptor yaddaşını parse etmir.


Buffer compute smoke testi artıq ardıcıl iki NVC1 dispatch yoxlayır. Birinci pass upload buffer-dəki structured SRV t0-dan oxuyur və 1024 elementlik aralıq A buffer-inə UAV u0 kimi yazır. UAV barrier-dən sonra A resursu NON_PIXEL_SHADER_RESOURCE vəziyyətinə keçirilir. İkinci pass A-dan SRV t0 kimi oxuyur və B buffer-inə UAV u0 kimi yazır; sonra hər iki nəticə readback üçün COPY_SOURCE vəziyyətinə keçirilir. Command processor-ə iki ayrı compute PSO və iki fiziki ardıcıl, iki girişli descriptor cədvəli qeydiyyata alınır. Test hər iki nəticəni CPU formuluna görə yoxlayır, descriptor ardıcıllığını təsdiqləyir və dörd descriptor-u yalnız submission fence tamamlandıqdan sonra azad edir. Bu, host D3D12 iki mərhələli dataflow testidir, Xbox GPU packet semantikasını deyil.


Compute pipeline qeydiyyatı artıq NVC1 üçün oxuduğu və yazdığı resursları elan edə bilir. Dispatch qeyd edilməzdən əvvəl command processor hər resource ID-ni tapır və izlənən state-i yoxlayır: shader read üçün NON_PIXEL_SHADER_RESOURCE biti tələb olunur (GENERIC_READ kimi uyğun read-only kombinasiyalar qəbul edilir), unordered write üçün isə dəqiq UNORDERED_ACCESS vəziyyəti tələb olunur. Qeydiyyatsız ID, səhv access tipi, təkrarlanan resource declaration və ya uyğun olmayan state tam preflight zamanı dispatch-i rədd edir; stream-dən heç bir native command yazılmır. Pipeline qeydiyyatda qaldığı müddətdə elan edilmiş host resurslarını saxlayır. Bu metadata host tərəfindən açıq verilir; Xbox shader bytecode və ya Xbox descriptor-larından avtomatik çıxarılmır.

İki mərhələli buffer smoke birinci pass üçün input SRV + aralıq UAV, ikinci pass üçün aralıq SRV + output UAV elan edir. Hər iki dispatch əvvəlcə output buffer COMMON vəziyyətində olarkən qəsdən çağırılır və command processor-un onları qeyd etmədən rədd etdiyi yoxlanılır. Düzgün state keçidlərindən sonra dispatch-lər icra olunur və hər iki readback yoxlanılır. Bu, host access metadata və state preflight mexanizmini yoxlayır; avtomatik Xbox shader reflection deyil.


Compute pipeline binding-ləri artıq descriptor cədvəlinin hər slotu üçün ardıcıl resource identity saxlayır. Buffer smoke native SRV/UAV descriptor-larını yaratmaq üçün istifadə edilən eyni NVD1 wire descriptor-larını decode edərək bu identity-ləri əldə edir. Qeydiyyat zamanı hər slotun resource ID-si və read/write rolu pipeline-in elan etdiyi resource-access məlumatı ilə müqayisə olunur; uyğun gəlməyən metadata pipeline qeydiyyata alınmamışdan əvvəl rədd edilir. Probe qəsdən səhv uyğunluq yaradır və heç bir pipeline qeydiyyatının saxlanmadığını yoxlayır. Bu, NVD1 mənbə metadata-sı üzərində host-side uyğunluq yoxlamasıdır: D3D12 descriptor məzmunu opaque olduğuna görə native heap-dən geri oxunmur və shader register reflection hələ bu metadata-ya qoşulmayıb.


Pipeline qeydiyyatı əlavə olaraq GPU descriptor-table başlanğıc handle-ını real shader-visible heap ilə yoxlayır: handle descriptor alignment-ına uyğun olmalı, heap daxilində başlamalı və elan edilmiş descriptor binding-lər üçün kifayət qədər slot saxlamalıdır. Smoke test heap-in sonundan başlayan handle təqdim edir və pipeline qeydiyyatının onu heç bir pipeline əlavə etmədən rədd etdiyini yoxlayır. Bu sərhəd yoxlaması host tərəfindən verilmiş table range-i təsdiqləyir; opaque native descriptor məzmununu oxumur.


Compute descriptor metadata-sı artıq hər slotun shader register və register space dəyərlərini saxlayır. Qeydiyyat mövcud root-table ABI qaydasını yoxlayır: yalnız register space 0, əvvəl t0-dan başlayan ardıcıl SRV slotları, sonra u0-dan başlayan ardıcıl UAV slotları. Mənfi smoke testi ilk SRV-ni t1-ə bağlayır və rədd edilməsini yoxlayır. Bu yoxlama host tərəfindən elan edilmiş table layout-unu pipeline-in root-table konvensiyası ilə müqayisə edir; hələ DXIL reflection deyil və kompilyasiya olunmuş shader bytecode-un həmin binding-lərdən həqiqətən istifadə etdiyini sübut etmir.

### DXC shader reflection

`ShaderCompiler` artıq DXC-dən həm DXIL faylını (`-Fo`), həm də compiler assembly listing faylını (`-Fc`) çıxarmağı tələb edir. Listing daxilindəki `Resource Bindings` cədvəli resource adı/tipi/formatı/dimension-u, register sinfi (`b`, `t`, `u`, `s`), register index-i, register space və binding sayına parse edilir. Reflection nəticəsi DXIL ilə birlikdə cache-lənir; əvvəlki yalnız-bytecode cache girişləri ilə qarışmaması üçün cache versiyası artırılıb. Parser testləri DXC daxili ID sütunu olan və olmayan cədvəlləri, dörd register sinfini, register space-i və səhv sətirləri yoxlayır. Bu, host shader üçün DXC HLSL/DXIL reflection listing-dir; Xbox shader container-lərini decode etmir, GTA VI shader semantikasını təsdiqləmir və Xbox shader-lərini translate etmir.


Compute PSO yaradılmamışdan əvvəl DXC reflection nəticəsi root signature ilə müqayisə olunur: SRV diapazonları t0-dan başlayan elan edilmiş aralığı, UAV diapazonları u0-dan başlayan aralığı tam örtməlidir; register space 0 olmalı, diapazonlar üst-üstə düşməməli, gözlənilməyən CBV/sampler binding-ləri rədd edilməlidir. Texture-sampling graphics probe da vertex mərhələsində boş resource cədvəli və pixel mərhələsində yalnız elan edilmiş SRV diapazonunu tələb edir. Bu yoxlama real kompilyasiya olunmuş host shader ilə host root table arasındakı uyğunsuzluğu tutur; GTA VI-nın proprietary shader binary-ləri haqqında nəticə vermir.


Reflection parser-i DXC-nin sənədləşdirilmiş listing formatına uyğundur: kiçik hərflə yazılan `Resource bindings:` başlığını, DXC daxili `ID` sütununu və faktiki `HLSL Bind` register sütununu bir-birindən ayırır. Compute pipeline obyektləri parse edilmiş reflection qeydlərini saxlayır. NVC1 qeydiyyatı artıq bu qeydləri tələb edir və SRV/UAV register slotlarını NVD1 descriptor identity-ləri ilə müqayisə edir; register, register space, resource sinfi və ya descriptor sayı uyğun gəlmədikdə pipeline qeydiyyata alınmır. Mənfi smoke testi reflection-dakı SRV-ni qəsdən t0 əvəzinə t1 edir və rədd edilməsini yoxlayır. Bu, host shader/descriptor uyğunluğunu yoxlayır, proprietary Xbox shader formatını yox.
