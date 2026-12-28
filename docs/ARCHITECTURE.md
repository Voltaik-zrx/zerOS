# Zerox mimarisi

Zerox, Linux'un katmanlı yapısını örnek alan monolitik bir çekirdektir. Amaç, aşırı düşük donanımlı x86_64 makinelerde (16–64 MiB RAM sınıfı) terminal tabanlı bir işletim sistemi çalıştırmak. Çekirdek küçük tutulur; pencere yöneticisi ve kabuk kullanıcı alanında çalışacaktır.

## Linux benzerliği

| Linux katmanı | Zerox karşılığı (hedef) |
|---|---|
| `arch/x86/` | `kernel/arch/x86_64/` — boot, GDT/IDT, PIC/PIT, sayfalama, sürücüler |
| `mm/` | `kernel/mm/pmm.c`, `vmm.c`, `kheap.c`; ileride slab ve geri verilebilir heap |
| `kernel/` (sched, fork, signal) | `kernel/proc/` — görevler, zamanlayıcı, ELF64 yükleyici, `fork`/`exec`/`waitpid`, sistem çağrıları; sinyaller ileride |
| `fs/` | `kernel/fs/` — VFS düğüm ağacı, salt okunur Zerofs initramfs ve başvuru sayımlı `struct file` fd nesneleri; ileride yazılabilir Zerofs/ATA |
| `drivers/` | `kernel/drivers/` — konsol, ATA (DMA/PIO) disk ve RAM disk sürücüsü |
| `lib/` | `kernel/lib/` — `string`, `kprintf` |
| kabuk / betik dili | `kernel/zbash/` — şimdilik çekirdek içi; ileride kullanıcı alanına taşınacak; `userland/sh.c` basit kullanıcı kabuğu |
| kullanıcı alanı (`init`, kabuk, WM) | `userland/` — statik `init`/`child`/`sh`/`cat`/`ls`; ileride `zwm` terminal pencere yöneticisi |

Monolitik çekirdek tercih edildi: düşük RAM'de modül yükleme ve dinamik bağlama maliyeti yok, hata ayıklama basit. Sürücüler derleme zamanında çekirdeğe bağlanır.

## Önyükleme akışı

1. GRUB, Multiboot 1 başlığıyla `zerox.elf`'i 1 MiB'e yükler ve 32-bit korumalı modda `_start`'a atlar (`eax` = sihirli değer, `ebx` = Multiboot bilgi yapısı).
2. `boot.S` (`.code32`) sihirli değer ve bilgi işaretçisini saklar; BSS'te üç sayfalık `boot_pml4`/`boot_pdpt`/`boot_pd` tablosunu sıfırlar.
3. İlk 1 GiB, 512 adet 2 MiB büyük sayfayla (PSE/PS biti) kimlik eşlenir.
4. PAE (CR4.PAE), EFER.LME, CR3 ve CR0.PG açılır; geçici GDT yüklenip `0x08` 64-bit kod segmentine uzak sıçrama yapılır.
5. `long_mode_start` (`.code64`) veri segmentlerini `0x10` yapar, 32 KiB çekirdek yığınını kurar ve `kernel_main(magic, mbi)` çağırır.

Sayfa tabloları `boot.S` içinde kurulur; `paging.c` durumu doğrular, EFER.NXE'yi (CPU destekliyorsa) açar ve raporlar. `vmm.c` bu önyükleme tabloları üzerinde dinamik 4 KiB eşlemeler yönetir. `kernel_main` sırası: `vmm_init` → `kheap_init` → `zerofs_init(zeros_initramfs, ...)` → `ata_init`/disk mount → `devfs_init`/`procfs_init` → `proc_init`. Gelecekte çekirdek yüksek yarıya (higher-half) taşındığında başlangıç tabloları yine boot aşamasında kurulacak, çekirdek çalışma sonrasında VMM ile yönetilecektir.

## Bellek düzeni

| Aralık | Kullanım |
|---|---|
| `0x000000–0x0FFFFF` | BIOS/EBDA/VGA/gerçek mod artıkları — PMM'de rezerve |
| `0x100000–_kernel_end` | Çekirdek görüntüsü, BSS (boot sayfa tabloları, yığın, PMM bitmap) |
| `_kernel_end` sonrası | PMM sayfa havuzu (VMM tabloları ve kheap sayfaları buradan gelir) |
| `0xFFFFB00000000000` | Kheap sanal penceresi: 64 KiB başlangıç, VMM ile büyüyerek en fazla 64 MiB |
| `0x0000008000000000` | Kullanıcı program tabanı (PML4 yuvası 1); ELF `.text`/`.rodata`/`.data` |
| `0x0000008001000000`'e kadar | Kullanıcı yığını: üstten 64 KiB (16 sayfa), `brk` ile görüntü sonundan büyür |
| `0x0000008010000000` | Kullanıcı `mmap` bölgesi başlangıcı (`brk` ile çakışmayacak şekilde) |
| `0x0000800000000000` | Kullanıcı adres sınırı (PML4 yuvası 256); ilk 512 GiB çekirdek alanıdır |
| Kalan kullanılabilir sayfalar | PMM havuzu (512 MiB'a kadar izlenir) |

- **PMM:** Multiboot bellek haritasındaki `type == 1` bölgeleri 4 KiB sayfa bitleriyle işaretler. İlk 1 MiB ve çekirdek görüntüsü rezerve edilir. `pmm_alloc_page`, `pmm_alloc_contiguous`, `pmm_alloc_contiguous_aligned`, `pmm_free_page`. Hizalı bitişik ayırıcı 2 MiB büyük sayfa gibi hizalar için kullanılır.
- **Kheap:** `0xFFFFB00000000000` yüksek yarı sanal penceresinde 16 sayfa (64 KiB) ile başlar. `kmalloc` uygun blok bulamazsa `kheap_grow` PMM'den yeni sayfalar alıp VMM ile pencerenin sonuna ardışık eşler (en az 32 KiB adımlarla, en fazla 64 MiB); son blok boşsa genişletir, değilse yeni boş blok ekler. 32 baytlık blok başlıklı first-fit ayırıcı: blok bölme, ileri/geri birleştirme, 16 bayt hizalama, `ZEROHEAP` sihirli sayısıyla bozuk blok denetimi. Heap sayfaları serbest bırakılmaz (shrink yok); slab önbellek henüz yok. Kheap adresleri artık fiziksel adres değildir; araçlar (çekirdek içi `pmm`/VMM) bu pencereyi kullanmaz.
- Kimlik eşlemesi 1 GiB olduğundan 512 MiB sınırındaki tüm fiziksel adresler doğrudan erişilebilir; VMM tablo sayfaları da bu pencere üzerinden doğrudan yazılır.

### Dinamik VMM

`kernel/mm/vmm.c` etkin adres alanının (`CR3`) dört seviyeli tablosu üzerinde çalışır (`kernel/include/zerox/vmm.h`):

- **API:** `vmm_map(virt, phys, flags)` tek 4 KiB sayfa, `vmm_map_2m` tek 2 MiB büyük sayfa, `vmm_unmap(virt)`, `vmm_protect(virt, flags)`, `vmm_lookup(virt, &phys, &flags)`, `vmm_map_range`/`vmm_unmap_range`. Bayraklar: `VMM_PAGE_WRITE`, `VMM_PAGE_USER`, `VMM_PAGE_NX`, önbellek/global bitleri; `PRESENT` otomatik eklenir. `VMM_KERNEL_RW`, `VMM_USER_RO` gibi kısayollar var.
- **Sayfa tablosu tahsisi:** Eksik ara tablolar PMM'den sıfırlanarak alınır; `vmm_map_range` yarı yolda hata verirse daha önce eklediği sayfaları geri alır. Boş kalan PT/PD/PDPT tabloları `vmm_unmap` sırasında serbest bırakılır; önyükleme tabloları (`boot_*`) asla serbest bırakılmaz. `vmm_get_stats()` tablo sayfası ve 4 KiB eşleme sayılarını verir.
- **Büyük sayfa bölme:** 4 KiB bir işlem 1 GiB veya 2 MiB büyük eşlemeye denk gelirse VMM önce ilgili üst seviye büyük sayfayı alt seviyeye böler (PS bitini temizleyip 512 girişlik tablo kurar), TLB'yi tümden temizler ve işlemi 4 KiB sayfada yapar. `vmm_map_2m` 2 MiB hizalı fiziksel/sanal adres ister.
- **TLB ve NX:** Her `map`/`unmap`/`protect` sonrası ilgili sanal adres `invlpg` ile geçersiz kılınır; büyük sayfa bölme veya üst seviye `USER` yükseltmesi CR3 yeniden yüklenerek tüm TLB temizlenir. CPU destekliyorsa `EFER.NXE` açılır; destek yoksa `VMM_PAGE_NX` sessizce düşürülür.
- **Adres alanları:** `vmm_create_as` yeni bir PML4 ayırır ve çekirdek yuvalarını (kimlik eşlemeli yuva 0 ve yüksek yarı yuvaları 256..511) paylaşır; kullanıcı yuvaları 1..255 özeldir. `vmm_map_as`/`lookup_as`/`protect_as`/`unmap_as` ve aralık sürümleri hedef PML4 üzerinde çalışır; `vmm_switch_as` CR3 değiştirir. `vmm_clone_as` kullanıcı yaprak sayfalarını fiziksel olarak istekli (eager) kopyalar; `vmm_destroy_as` kullanıcı sayfalarını, ara tabloları ve PML4'ü PMM'e geri verir. Kullanıcı sayfaları hiçbir zaman paylaşılmaz.
- **Sınır:** Çekirdek hâlâ aşağı yarıda kimlik eşlemeli çalışır (higher-half taşıma yok); talep üzerine sayfalama ve copy-on-write yoktur. Çekirdek `#PF`'si tanılama sonrası `kpanic` eder; ring-3 `#PF`'si ve diğer istisnaları yalnız ilgili süreci sonlandırır.

`vmmtest` komutu 4 KiB map/lookup/protect/unmap, TLB geçersizleştirme, aralık geri alma, 2 MiB bölme, özel adres alanı oluşturma/klonlama/geri kazanımını doğrular; `make test` içinde çalışır. İstatistiklerde `mapped_pages` 4 KiB sayfa eşdeğeridir: 2 MiB büyük eşleme 512 sayfa sayılır; büyük sayfa bölmek toplamı değiştirmez.

## CPU ve kesmeler

- **GDT:** 0 boş, `0x08` çekirdek kodu (L=1), `0x10` çekirdek verisi, `0x18` kullanıcı verisi, `0x20` kullanıcı kodu (L=1), `0x28` 64-bit TSS (16 baytlık descriptor). TSS'in `rsp0` alanı ring 3→0 geçişi için etkin görevin çekirdek yığınını (PID 0'da 32 KiB önyükleme yığını, kullanıcı görevlerinde 16 KiB), `ist[0]` alanı `#DF` için 8 KiB ayrı IST1 yığınını gösterir.
- **IDT:** 256 giriş; 0–31 CPU istisnaları, 32–47 8259 PIC IRQ'ları (master `0x20`, slave `0x28`), 128 (`0x80`) DPL 3 sistem çağrısı kapısı. İstisna/IRQ kapıları `0x8E` (present, ring 0, interrupt gate); vektör 8 (`#DF`) IST1 kullanır, sistem çağrısı kapısı `0xEE` (DPL 3) kullanır.
- **ISR kütükleri:** `isr_stubs.S` her vektör için hata kodu olan/olmayan kısayol üretir; ortak yol 15 GPR'yi `struct regs` düzeninde yığına iter, yığını 16 bayta hizalar, `isr_handler` çağırır ve `iretq` ile döner.
- **Hata:** Çekirdek istisnaları vektör adı, hata kodu, RIP/CS/RFLAGS ve GPR'lerle dökülür; `#PF` ayrıca CR2'yi, hatanın türünü (not-present/protection, okuma/yazma, kullanıcı/çekirdek, reserved bit, komut getirme) ve `vmm_lookup` ile mevcut eşlemeyi raporlar; ardından `kpanic` eder. Ring 3'ten gelen istisnalar yalnız ilgili süreci sonlandırır.
- **Sürücüler:** PIT kanal 0 mod 3, 100 Hz; PS/2 klavye IRQ1 + 256 baytlık ring buffer + US set-1 tuş haritası (Shift destekli); COM1 38400 8N1 anketli giriş/çıkış; ATA primary bus (IRQ14 + PCI bus-master DMA, PIO yedeği; bkz. aşağıda); VGA 0xB8000 metin tamponu, `0x3D4/0x3D5` imleç.

## Sanal dosya sistemi ve Zerofs

- **Düğüm ağacı:** `kernel/fs/vfs.c` kökü `/` olan ağaç düğümleri tutar (`struct vfs_node`: ad, tür `ZDT_DIR`/`ZDT_FILE`, veri işaretçisi, boyut, ebeveyn, çocuk/komşu bağları, yazılabilirlik). `vfs_lookup` mutlak ve göreli yolları, `.`/`..` bileşenlerini ve sondaki `/` kuralını çözer; `vfs_read_node` doğrudan imaj baytlarından okur; `vfs_build_path` `getcwd` için yolu kurar.
- **Aygıt dizini:** `devfs_init()` (kernel/fs/vfs.c) `/dev/null`, `/dev/zero` ve `/dev/ram0` düğümlerini ekler. `/dev/null` kullanıcı VFS okumasında EOF verir; zbash yazımları `zb_file_open` içindeki tek örnekli bit-kovasına atar ve düğüm `rm`/`mv` ile kaldırılamaz. `/dev/zero`, kullanıcı alanı `read` sistem çağrısında istenen uzunlukta sıfır bayt üretir; zbash dosya yardımcıları henüz bu davranışı sunmaz. `/dev/ram0` yazılabilir 64 KiB RAM disk aygıtıdır; `read`/`write`/`lseek` fd offset'iyle bayt erişimi verir, kapasite dışı yazma `-ZE_NOSPC` döner ve `O_TRUNC` tüm diski sıfırlar.
- **RAM disk:** `kernel/drivers/ramdisk.c` 128 × 512 baytlık (64 KiB) statik bellek tamponunu yönetir. Sektör API'si (`ramdisk_read_sectors`/`ramdisk_write_sectors`, LBA sınır denetimli) ileride blok aygıt katmanı için, bayt API'si (`ramdisk_read`/`ramdisk_write`) `/dev/ram0` için kullanılır. İçerik yalnız çekirdek ömrü boyunca kalır; diske yazılmaz.
- **Proc bilgi düğümleri:** `procfs_init()` `/proc/uptime`, `/proc/meminfo` ve `/proc/partitions` dosyalarını salt okunur VFS aygıtları olarak ekler. İçerik her `read` sırasında üretilir; sayaçlar ve disk bölüm listesi anlık durumdur. Bunlar henüz genel mount edilebilir procfs veya süreç başına düğümler değildir.
- **Yazılabilir ramfs:** `/tmp` boot sırasında yazılabilir VFS dizini olarak açılır. `O_CREAT` burada dosya oluşturur; `O_TRUNC`, `O_APPEND`, fd offset'i, okuma ve yazma çalışır. Dosya içeriği kheap'te büyüyen tamponda tutulur (dosya başına 1 MiB); kalıcı değildir. Alt dizin oluşturma, silme/rename ve yazılabilir disk Zerofs henüz yoktur.
- **Zerofs imajı:** `scripts/mkzerofs.py` initramfs ağacını ve `/bin` ELF'lerini sıralı bir ikili imaja paketler: 16 baytlık başlık (`"ZEROFS1\0"`, sürüm 1, giriş sayısı) ardından `[tür, yol_uzunluğu, veri_uzunluğu, yol, veri]` girişleri. `scripts/embed_blob.py` imajı `zeros_initramfs` sembolü olarak çekirdek görüntüsüne gömer. `kernel/fs/zerofs.c` imajı önyüklemede doğrular, düğümleri `kmalloc` ile kurar; dosya verileri imajın içine işaret eder (kopyalanmaz), bu yüzden VFS salt okunurdur.
- **Dosya nesneleri ve fd'ler:** `struct file` (`kernel/fs/file.c`) başvuru sayımlıdır; düğüm + açık dosya konumu (`offset`) + erişim bayraklarını tutar ya da konsol akışıdır (0 giriş, 1/2 çıkış). Her görevin `fds[16]` tablosu ve `cwd` düğümü vardır. Yeni süreçler fd 0/1/2 için ayrı konsol nesneleri alır; `fork` fd'leri başvuru sayımıyla paylaşır (açık dosya konumu ortak kalır) ve `cwd`'yi kopyalar; `exec` fd'leri ve `cwd`'yi korur; süreç kapanışında ve zombi toplamada fd'ler bırakılır.
- **Disk mount:** Önyüklemede `ata_init` primary bus'taki sürcüleri IDENTIFY ile keşfeder (model ve LBA28 sektör sayısı; ATAPI algılanır ama kullanılmaz). `zerofs_mount_first_partition` ATA diskindeki MBR primary girdilerini veya koruyucu MBR arkasındaki GPT tablosunu tarar; başlık/tablo CRC ve bölüm LBA sınırları doğrulanır, ilk uygun bölümü seçer ve bölüm başından en fazla 128 sektörü (64 KiB) DMA (yoksa PIO) ile kheap'e kopyalar; imaj doğrulanır ve ağaca `/disk` (mount noktası yoksa oluşturulur) altına eklenir. Bölüm imajı bellekte kalır — dosya verileri ona işaret eder. Disk yoksa mount atlanır, önyükleme initramfs ile devam eder.
- **Şimdilik sınırlar:** fs salt okunur; yazma `-EROFS` döner. Boot otomatik olarak ilk uyumlu MBR bölümünü `/disk`'e bağlar; syscall ve `/bin/mount` ayrı MBR/GPT bölümünü kullanıcı seçtiği yeni yola bağlar. `/proc` bilgi düğümleri, `/dev/null`, `/dev/zero`, `/dev/ram0`, boru ve yazılabilir `/tmp` ramfs vardır; yazılabilir Zerofs/disk dosya sistemi yoktur. `getdents` `struct zeros_dirent` dizilerini döndürür; küçük tampon `-EINVAL` olur.

## ATA sürücüsü

`kernel/drivers/ata.c` primary ATA bus'ında (I/O `0x1F0..0x1F7`, control `0x3F6`) LBA28 erişimi sunar; PCI bus-master IDE denetleyicisi varsa DMA, yoksa anketli PIO kullanır:

- **IDENTIFY (0xEC):** master/slave sürücü seçimi sonrası LBA mid/hi baytlarıyla ATA/ATAPI ayrımı yapılır; model dizgisi (word 27..46, bayt takaslı) ve LBA28 sektör sayısı (word 60/61) okunur. Boş slot 0xFF/0x00 status ile ayırt edilir.
- **PCI bus-master DMA:** PCI sınıfı 0x0101 (IDE), primary kanal legacy/compatibility modu ve bus-master yetenekli işlevler taranır; BAR4 16-bit I/O tabanı doğrulanır ve yalnız tampon/PRDT ayrıldıktan sonra command bus-master/I/O bitleri açılır. IRQ14 için tek sektörlük PRDT ve 512 baytlık DMA tamponu PMM'den ayrılır. Okuma/yazma sektör başına `READ DMA` (0xC8) / `WRITE DMA` (0xCA) komutu, doğru BM yön biti (okuma 0, yazma 0x08) ve START ile başlatılır; kurulum ve komut gönderimi kesmeler kapalı yapılır, bekleme sırasında IRQ14 geçici açılır ve çağıranın IF değeri geri yüklenir. IRQ14 işleyicisi yalnız BM IRQ/error bayrağı ve etkin DMA varken tamamlanma kaydeder, BM status/error bitlerini temizler ve ATA status'unu okur; bekleme hem IRQ bayrağını hem ACTIVE/ERROR durumunu doğrular. DMA hata/zaman aşımında BM durdurulur, PCI bus-master kapatılır, IRQ14 maskelenir, ATA soft reset atılır ve işlem PIO ile yeniden denenir. Yazma sonrası `FLUSH CACHE` (0xE7) gönderilir.
- **PIO yedeği:** LBA28 adresleme (`READ SECTORS` 0x20 / `WRITE SECTORS` 0x30), komut başına en fazla 256 sektör; her sektör öncesi BSY/DRQ bekleme (sınırlı döngü, hata/timeout dönüşü). Yazma sonrası `FLUSH CACHE` (0xE7) ile sürücü önbelleği taflenir. Sektör sınırı aşımı ve ATAPI reddi denetlenir.
- **Bekleme:** ~400ns gecikmeler alternatif status okumasıyla; IRQ14 slave PIC'in IRQ2 cascade hattı üzerinden gelir, `pic_unmask` slave hatlarını açarken cascade hattını da açar.
- **Bölüm tabloları:** MBR 0x55AA imzası ve 4 primary girdi desteklenir; extended/logical MBR bölümleri desteklenmez. Koruyucu MBR ile GPT başlığı LBA1'den okunur; revision/başlık boyu, header CRC32, entry array CRC32, giriş sayısı/boyu ve bölüm kullanılabilir LBA sınırları doğrulanır. En fazla 128 GPT girdisi, her biri 128..512 bayt; mevcut ATA LBA28 sınırını aşan girdiler reddedilir. GPT backup header recovery henüz uygulanmadı.
- **Test diski:** `scripts/mkdiskimg.py`, `scripts/mkzerofs.py` ile üretilen disk imajını 256 sektörlük iki MBR bölümlü ve ayrı bir 256 sektörlük GPT test diskini üretir. QEMU testinde MBR disk primary master, GPT disk primary slave olarak bağlanır; `disktest` son sektörde pattern yaz/oku/doğrula yapar (`snapshot=on` sayesinde imaj dosyası bozulmaz).

## Süreçler, kullanıcı alanı ve sistem çağrıları

- **Görevler:** `kernel/proc/proc.c` sabit 32 girişli görev tablosu tutar. PID 0 çekirdek kabuğudur ve önyükleme yığınında koşar. Kullanıcı görevlerinin 16 KiB `kmalloc` çekirdek yığını, özel PML4'ü, kalıcı kaydedicileri tutan `struct context` bağlamı, ilk/kayıtlı kullanıcı çerçevesi (`struct regs`), `brk`/`mmap` durumu, `fds[16]` tablosu ve `cwd` düğümü vardır. `tss.rsp0` her bağlam değişiminde yeni görevin çekirdek yığını tepesine ayarlanır (`gdt_set_kernel_stack`).
- **Bağlam değişimi:** `proc_asm.S` içindeki `swtch(old, new)` kalıcı kaydedicileri ve dönüş adresini kaydedip yeni çekirdek bağlamına atlar. Yeni görev `task_launch` üzerinden ilk `struct regs` çerçevesini `task_enter_user` ile `iretq` kullanarak ring 3'e döner. Kesmeler bağlam değişimi sırasında kapalıdır; yeni kullanıcı çerçevesi `RFLAGS.IF=1` ile döner.
- **Zamanlayıcı:** PIT IRQ0 her tick'te uyuyan (`sleep`) görevleri uyandırır ve etkin kullanıcı görevinin dilimini artırır. 2 tick dolunca `sched_on_irq` kesme dönüşünde yuvarlak-robin seçim yapar. Çekirdek modu kesmeleri öncelenmez; çekirdek kabuğu `waitpid`/`yield` ile kooperatif bırakır. Çalışabilir görev yoksa zamanlayıcı `sti; hlt; cli` ile bir sonraki kesmeye kadar bekler.
- **ELF64 yükleme:** `kernel/proc/elf.c` yalnız statik `ET_EXEC` x86_64 ELF kabul eder. `PT_LOAD` dilimleri sayfa hizalı ayrı izinlerle (RX/RX NX/RW NX) taze PMM sayfalarına yüklenir; dosya baytları kopyalanır, BSS sıfır kalır. Yığın üstten 16 sayfa (64 KiB) eşlenir. Kullanıcı programları `userland/user.ld` ile `0x8000000000` tabanına `-mcmodel=large` ile bağlanır; `/bin/{init,child,sh,cat,ls,mount}` ELF'leri `build/initramfs.img` Zerofs imajına, o da `zeros_initramfs` olarak çekirdeğe gömülür. `exec`/`execve` dosyayı cwd'ye göre çözer, argümanları yeni kullanıcı yığınına (`argv` dizisi + NULL) yazar ve girişte `rdi=argc`, `rsi=argv` verir; `crt0.S` bu kayıtları `main(argc, argv)`'ye aktarır.
- **Sistem çağrısı ABI'si:** `int 0x80` (IDT vektör 128, DPL 3, interrupt gate). Numara `rax`, argümanlar `rdi, rsi, rdx, r10, r8, r9`, dönüş `rax` (negatif hata kodu). Çağrılar `include/zeros/syscall.h` içinde ortaktır: `exit`(1), `read`(2), `write`(3), `fork`(4), `exec`(5, ikinci argüman `argv` işaretçisi), `waitpid`(6), `getpid`(7), `getppid`(8), `yield`(9), `sleep`(10), `ticks`(11), `brk`(12), `mmap`(13), `munmap`(14), `open`(16), `close`(17), `lseek`(18), `stat`(19), `getdents`(20), `chdir`(21), `getcwd`(22), `dup`(23), `dup2`(24), `fcntl`(25), `pipe`(26), `kill`(27), `sigaction`(28), `getpgid`(29), `setpgid`(30), `setsid`(31), `sigreturn`(32), `tcgetpgrp`(33), `tcsetpgrp`(34), `mount`(35); 15 şimdilik ayrılmıştır. `waitpid(pid,status,options)` üçüncü argümanda `ZWNOHANG`/`ZWUNTRACED` alır; durdurulmuş çocuk `status=(signal<<8)|0x7f` ile döner ve `ZWIFSTOPPED`/`ZWSTOPSIG` makroları bunu çözer. Eski `waitpid(pid,status)` sarmalayıcısı options=0 kullanır. `sigaction` default/ignore ve user handler kabul eder; syscall sınırında handler/restorer adresleri user-executable eşlemelerde doğrulanır. Kernel tam `struct regs` bağlamını görev içinde saklar, kullanıcı stack'ine yalnız restorer adresi yazar; userland trampoline `sigreturn` ile bağlamı kernelden geri alır. `struct zeros_sigaction` sırası `handler`, `mask`, `flags`, `restorer` ve x86_64 boyutu 32 bayttır. Mask'te SIGKILL/SIGSTOP kaldırılır, flags şu an sıfır olmalıdır. Bekleyen sinyaller bit maskesinde birleştirilir. `kill(pid,sig)` PID'ye, `kill(0,sig)` çağıranın process group'una, `kill(-pgid,sig)` belirtilen group'a yollar; `sig=0` varlık/erişim kontrolüdür. SIGSTOP/SIGTSTP varsayılanı görevi durdurur; SIGCONT görevi runnable yapar ve varsayılanında başka işlem yapmaz. Diğer default action hedefi `128+sig` status ile zombi yapar. `waitpid`, pipe read/write ve console read sinyalde `-ZE_INTR` ile uyanır; maskelenmemiş pending signal syscall/IRQ dönüşünde teslim edilir. `fork` disposition, mask ve pending set'i kopyalar; `exec` caught handler'ları default'a sıfırlar ve pending/mask'i temizler. İlk kullanıcı görevi kendi session/process-group lideridir; `fork` alanları devralır, `setpgid` aynı session içinde görev/çocuğu taşır, `setsid` yeni session/group kurar. Tek konsolun controlling session’ı ilk kullanıcı göreviyle bağlanır; o session’daki son canlı süreç bitince terminal serbest kalır. `tcgetpgrp`/`tcsetpgrp` yalnız controlling session’a ait console fd’sinde çalışır ve aynı session’daki canlı group’u foreground yapar. `console_read_user` Ctrl+C/SIGINT ve Ctrl+Z/SIGTSTP sinyallerini terminal foreground group’una yollar. `/bin/sh` komut/pipeline başına job ve process group kurar; `&` ile arka plan başlatır, `jobs` listeler, `bg` devam ettirir ve `fg` terminali geri verip bekler. Tam POSIX TTY disiplini (özellikle arka plan terminal okuması için SIGTTIN) henüz yok.
- **Mount syscall:** `mount(drive, partition, mountpoint)` ATA drive numarasını 0 tabanlı, bölüm numarasını 1 tabanlı alır (MBR 1..4, GPT tablo girdisi 1..128). Kullanıcı yolu `copy_user_string` ile kernel tamponuna alınır; mount sadece geçerli Zerofs bölümünü açar, var olan mount hedefini `-ZE_EXIST` ile reddeder. `/bin/mount DRIVE PARTITION MOUNTPOINT` aynı ABI’yi kullanır. GPT koruyucu MBR algılanınca başlık ve bölüm tablosu CRC32 ile doğrulanır; kullanılmayan girdiler atlanır, LBA28 dışındaki bölümler reddedilir.
- **Kullanıcı bellek erişimi:** `copy_from_user`/`copy_to_user`/`copy_user_string` adresin `0x8000000000..0x800000000000` aralığında olduğunu ve etkin sayfa tablolarında `USER` (yazma için ayrıca `WRITE`) izni bulunduğunu doğrular; sayfalar fiziksel kimlik eşlemesi üzerinden parça parça kopyalanır. Böylece çekirdek, kullanıcının ham işaretçisine güvenmez.
- **Süreç işlemleri:** `fork` adres alanını `vmm_clone_as` ile kopyalar, fd'leri başvuru sayımıyla paylaşır, `cwd`'yi kopyalar ve alt göreve ebeveynin `struct regs` çerçevesini `rax=0` olarak verir. `exec`/`execve` VFS'ten yeni adres alanı yükleyip `argv` kurar, CR3'ü değiştirir, eski alanı yok eder ve çağıranın çerçevesini yeni giriş adresine çevirir; fd'ler ve `cwd` korunur. `exit` görevi zombi yapar, fd'lerini bırakır, ebeveyni uyandırır ve çocuklarını PID 0'a devreder; `waitpid` zombi çocuğu toplayıp çekirdek yığınını, fd'lerini ve adres alanını serbest bırakır. SIGSTOP/SIGTSTP görevi `stopped` durumuna alır; SIGCONT yeniden runnable yapar. `waitpid(..., ZWUNTRACED)` stop bilgisini çocuğu toplamadan döndürür, `ZWNOHANG` beklemeden kontrol eder. Konsol `read` giriş yokken `proc_sleep(10)` ile bekler; böylece kullanıcı kabuğu giriş beklerken diğer görevler çalışabilir.
- **Kullanıcı programları:** `/bin/init` VFS, fd, cwd, argv, fork-paylaşımlı offset, zamanlayıcı, izolasyon, pipe ve stop/continue testlerini koşar; `/bin/sh` etkileşimli kabuktur (satır tamponu, backspace, Ctrl+C/Ctrl+Z, `cd`/`pwd`/`echo`/`help`/`exit`, `jobs`/`fg`/`bg`, `&`, harici komutlar için `fork`+`execve`+`waitpid`, tek `|` ile iki komutlu pipeline); pipeline çocukları `dup2` ile bağlanır ve tüm süreçlerde kullanılmayan fd'ler kapatılır. `/bin/cat` dosya argümanları yoksa stdin'i kopyalar ve kesilen okumayı yeniden dener; `/bin/ls` VFS üzerinde çalışır. Çekirdek kabuğundaki `init`/`sh`/`run <ad>` komutları `/bin` altından süreç başlatır.
- **Hata yalıtımı:** Ring 3'ten gelen CPU istisnaları (`#PF`, `#GP`, ...) çekirdeği `kpanic` etmez; hata dökümü basılır, süreç `128 + vektör` çıkış koduyla sonlandırılır. Örneğin kullanıcı çekirdek belleğine erişirse `#PF` (protection, user) alır ve yalnız o süreç ölür.
- **Sınır:** `fork` sayfaları istekli kopyalar (COW yok); sinyal, iş denetimi, boru, `dup`/`dup2`/`fcntl` ve yazılabilir dosya sistemi yoktur. `exec` yalnız çalıştırılabilir dosyaları yükler (ELF doğrulaması yoksa `-ENOEXEC`); argv en fazla 16 giriş × 128 bayt. Dosya okuma/yazma fd tabanlıdır ama yazma salt okunur VFS'te `-EROFS` döner. ZWM bu katmanın üstüne M5'te gelecek.

## Konsol ve kabuk

`console_putc` aynı karakteri VGA'ya ve COM1'e yazar; `\n` seri tarafta `\r\n` olur. Kabuk hem klavye ring buffer'ını hem seri alıcıyı yoklar; başka iş yokken `hlt` ile 100 Hz zamanlayıcı kesmesini bekler. Bu, başsız (headless) testte seri hattan komut beslemeyi ve QEMU `sendkey` ile gerçek PS/2 klavye yolunu ayrı ayrı doğrulamayı mümkün kılar.

Konsol ayrıca iç içe bir **yakalama yığını** (`console_push_sink`/`console_pop_sink`) sunar. Bir yakalayıcı etkinken `console_putc` VGA/seri CRLF dönüşümü yapmadan en üstteki yakalayıcıya yazar; bu sayede `zbash` boru ve komut ikameleri, mevcut çekirdek komutlarının `kprintf` çıktısını da toplayabilir.

### zbash betik motoru

Etkileşimli kabuk (`kernel/shell.c`) satırları 4 KiB biriktirir, `zbash_eval` çağırır ve eksik girdide `> ` devam istemine geçer. `shell.c` ayrıca ANSI/PS/2 girdisini yorumlayan satır düzenleyiciyi, 16 komutluk RAM geçmişini, komut/yol sekme tamamlamasını ve `read` için etkileşimli satır okuma geri çağrısını (`zbash_set_input_cb`) sağlar. Dil çekirdeği (`kernel/zbash/`) proses gerektirmez:

- **Ayrıştırma:** sözcüksel çözümleyici ham sözcükleri ve işleçleri üretir; özyinelemeli iniş ayrıştırıcı AST'yi çağrı başına arena'da kurar. Sözdizimi hataları `ZBASH_ERROR`, kapanmamış yapılar `ZBASH_INCOMPLETE` döndürür.
- **Genişletme:** `zb_expand.c` tırnak kaldırma, değişken/özel parametre genişletmeleri, tırnaksız sözcük bölme, `$(( ))` öncelikli aritmetik değerlendirici ve `$( )` iç içe komut ikamesini yürütür.
- **Yürütme:** `zb_exec.c` listeleri, kısa devreli `&&`/`||`, olumsuzlamayı, ardışık yakalamalı boru hattını, yönlendirmeleri, bileşik komutları, fonksiyon çağrılarını ve akış denetimini işler. Boru aşamaları ve `( )`/`$( )` çağıran kabuğun değişken, fonksiyon, konum parametresi ve akış durumunu klonlayarak alt kabuk benzeri yalıtım sağlar.
- **Durum:** değişkenler, fonksiyonlar (gövde kaynağı çağrıda yeniden ayrıştırılır), fonksiyon başına yerel değişken kareleri, konum parametreleri, cwd, RAM dosyaları ve RAM dizinleri `struct zbash` içinde tutulur (oturumluk, kalıcı değil). Yollar cwd'ye göre sözcüksel normalize edilir; `>`/`>>`/`<`, `mkdir`/`rmdir`/`rm`/`touch`/`cp`/`mv` hedefleri VFS dizinlerini gölgelemeyen kanonik RAM yollarıdır; yeni RAM dosya/dizinleri yalnız var olan bir dizin altında oluşabilir. `cd`/`pwd`/`ls` VFS dizinlerini ve RAM dosya/dizinlerini birleştirir.
- **Yerleşikler ve geri çağrı:** `zb_builtins.c` dil yerleşiklerini, `zb_utilcmds.c` `cat`/`tee`/`ls`/`wc`/`tr`/`grep`/`head`/`tail`/`sort`/`uniq` yardımcılarını ve sekme tamamlama için yol eşleşmesini sağlar. VFS aygıt düğümleri (ör. `/proc`) `vfs_read_node()` üzerinden okunur; bu nedenle akış araçları dinamik içeriği de tüketebilir. Tanınmayan komutlar `zbash_command_cb` geri çağrısına düşer (çekirdek kabuğunda `help`, `info`, `mem`, `reboot` vb.).

Dil kapsamı ve bilinçli sınırlar için [`BASH.md`](BASH.md) dosyasına bakın. `zbash` hâlâ çekirdek içinde (PID 0 kabuğu) çalışır; kullanıcı alanına taşındığında konsol yakalama, RAM dosya ve geri çağrı katmanları dosya tanımlayıcıları, borular ve `exec` ile değiştirilecek; ayrıştırıcı/genişletme/yürütücü çekirdeği korunacaktır.

## Terminal pencere yöneticisi vizyonu

Pencere yöneticisi çekirdeğe gömülmeyecek; Linux'taki X/Wayland gibi kullanıcı alanında bir süreç olacak:

1. Çekirdek sanal konsollar (TTY) ve hücre tabanlı ekran tamponu sunar.
2. `zwm` istemcileri sabit hücre ızgarasında çizer; pencere çerçeveleri, odak, bölme, sekme ve durum çubuğu box-drawing karakterleriyle çizilir.
3. Girdi olayları (tuş, fare yok) etkin pencereye yönlendirilir; düşük RAM için tek renk çifti + vurgu rengi yeterlidir.
4. Başlangıç hedefi 80×25 VGA metin modu; ileride 80×50/132×60 metin veya düşük çözünürlüklü framebuffer.

## Kod kuralları

- Çekirdekte libc yok; yalnız `kernel/lib/` ve derleyicinin ürettiği `memset`/`memcpy` sembolleri kullanılır.
- Derleme: `-m64 -ffreestanding -fno-pic -fno-pie -fno-stack-protector -fno-builtin -mno-red-zone -mno-mmx -mno-sse -mno-sse2 -mcmodel=small`.
- Kayan nokta ve SSE çekirdekte kullanılmaz (bağlam değiştirme maliyetini önlemek için).
- Assembler dosyalarında `.code32`/`.code64` açıkça belirtilir.
