# Guest executable porting — mərhələ 0

Bu mərhələnin məqsədi istifadəçinin lokal olaraq təqdim etdiyi Xbox game executable-ının formatını dəyişiklik etmədən anlamaqdır. Hələ heç bir game code icra edilmir.

## 1. PE image inspection

~~~powershell
cargo run --manifest-path engine/nullvi/Cargo.toml -- inspect-pe --game "D:\Games\GTA6\game_scarlett_master.exe" --json > .\game_pe_report.json
~~~

Komanda game_scarlett_master.exe faylını yalnız oxuyur. PE DOS/COFF header-ləri, PE32/PE32+ optional header, subsystem marker, section RVA/raw layout və adi import descriptor/thunk-ları yoxlanılır. Parser zədələnmiş offset, fayldan kənar section və etibarsız import RVA-larını rədd edir. Böyük və ya qeyri-standart container faylları ayrıca format analizinə ehtiyac yarada bilər.

## 2. Hesabatdan sonra qərar veriləcək iş

- **PE image mapper:** SizeOfImage/section məlumatı əsasında guest virtual image layout-u hazırlamaq.
- **Relocation applier:** yalnız təsdiqlənmiş relocation növlərini yoxlayaraq tətbiq etmək.
- **Import manifest:** Xbox sistem DLL-ləri və symbol-ları üçün host-side compatibility manifest yaratmaq. Tanınmayan import-u saxta şəkildə uğurlu göstərmək olmaz.
- **Guest memory:** image mapping, committed region, protection və address translation.
- **CPU execution:** Xbox title-in tələb etdiyi ISA və ABI dəqiqləşəndən sonra interpreter/recompiler seçmək.

Bu mərhələlərdən heç biri hələ implementasiya edilmiş sayılmır. PE inspector yalnız giriş formatını ölçür.

## Təhlükəsizlik və uyğunluq sərhədi

Inspector executable-a yazmır, oyun kodunu işə salmır, DRM/signature yoxlamasını keçmir və protected content-i açmır. Növbəti loader mərhələsi də executable-ın qoruma mexanizmlərini sındırmaq əvəzinə açıq PE strukturları və qanuni host API compatibility üzərində qurulmalıdır.

**Uğur meyarı:** istifadəçinin build-i üçün etibarlı JSON hesabatı almaq və architecture/subsystem/section/import layout-unu təsdiqləmək. Bu, GTA VI-nın açılması və ya işləməsi demək deyil.
