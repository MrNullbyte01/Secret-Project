# NULL-VI Engine — quraşdırma və istifadə

Bu layihə sıfırdan yazılmış, bütün Xbox oyunlarını açan emulator kimi təqdim edilmir. Real Xbox Series uyğunluq nüvəsi, PE loader/HLE, D3D12 GPU qatı və shader translator Vice-Tay-dan götürülüb və konkret commit-ə bağlanıb. NULL-VI isə öz Windows/DXGI hardware probe, 4 GB VRAM profili, shader hazırlama idarəetməsi, runtime başlatma və yaddaş telemetry modullarını əlavə edir.

## Nə əlavə olunub?

- Windows-un real RAM və commit limitini GlobalMemoryStatusEx ilə oxuyur.
- DXGI vasitəsilə NVIDIA adapterini seçir; mövcud olduqda VRAM budget və istifadəsini ölçür.
- 4 GB sinif kart üçün 1080-to-1440, DLSS Performance, Frame Generation OFF, 75% texture room, 256 MB buffer-copy limiti və 8 fiziki nüvə üçün 3 pipeline worker profili qurur.
- Vice-Tay-in shader translation, pipeline preload, PE import census və game run əmrlərini çağırır.
- Hər saniyə RAM, commit və VRAM göstəricilərini logs\run-*.csv faylına yazır.

## Quraşdırma

~~~powershell
git clone --recurse-submodules -b null-vi-engine-3050ti https://github.com/MrNullbyte01/Secret-Project.git NULL-VI
Set-Location NULL-VI
cargo build --release --manifest-path .\engine\nullvi\Cargo.toml
.\engine\nullvi\target\release\nullvi.exe probe
.\engine\nullvi\target\release\nullvi.exe build
~~~

İlk build tam Vice-Tay Rust workspace və D3D12 shader translator-u da compile edir. Windows üçün Rust stable/MSVC və Visual Studio C++ Build Tools lazımdır.

## Shader compile və oyun

~~~powershell
.\engine\nullvi\target\release\nullvi.exe profile
.\engine\nullvi\target\release\nullvi.exe shaders --game "C:\path\to\game_scarlett_master.exe"
.\engine\nullvi\target\release\nullvi.exe preload --game "C:\path\to\game_scarlett_master.exe"
.\engine\nullvi\target\release\nullvi.exe run --game "C:\path\to\game_scarlett_master.exe"
~~~

run --preload-shaders shader translation və əvvəlki run-lardan qeydə alınmış pipeline warm-up-ı oyun başlamazdan qabaq edir. İlk shader cache hazırlığı uzun çəkə bilər. Oyunun ilk dəfə yaratdığı yeni pipeline-lar yenə runtime zamanı compile oluna bilər.

F3 panelində Render FPS və frametime göstəricilərinə bax. Frame Generation söndürülür ki, interpolated FPS real render FPS ilə qarışmasın. CSV FPS yazmır; RAM/commit/VRAM istifadəsini yazır.

## 3050 Ti üçün limitlər

Vice-Tay upstream sənədlərində Series X üçün təxminən 48 GiB RAM+pagefile commit tələbatından danışır. NULL-VI Windows-un faktiki commit limitini ölçüb çatışmazlığı xəbər verir. Pagefile commit limitini artıra bilər, lakin fiziki RAM/VRAM yaratmır və paging çox yavaş ola bilər.

Upstream bir 4 GB kartda device-lost problemi də qeydə alıb. RTX 3050 Ti 4 GB üzərində bu layihədə hələ oyun benchmark-ı aparılmayıb. 30 FPS zəmanəti yoxdur. Oyunun faylları, DRM, hesab və lisenziya yoxlamaları dəyişdirilmir.
