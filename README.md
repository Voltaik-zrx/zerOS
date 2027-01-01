# ZerOS

Sıfırdan yazılan, Unix/Linux mimarisine benzeyen, **terminal tabanlı** ve aşırı düşük donanımlı cihazları hedefleyen işletim sistemi.

Çekirdeğin adı **Zerox**. Depo şu anda **Zerox 0.1.0-alpha** çekirdeğini içeriyor: x86_64 long mode'da açılan, kesmeli, dinamik bellek yöneticili, ring 3 kullanıcı süreçlerini, dosya tanımlayıcılarını, salt okunur **Zerofs** initramfs'ini ve sistem çağrılarını çalıştıran; etkileşimli çekirdek kabuğuna, Bash uyumlu **zbash** betik diline ve kullanıcı alanında çalışan `sh`/`cat`/`ls` araçlarına sahip bir çekirdek.

> **Hedef mimari:** x86_64 (64-bit). İlk deneme yanlışlıkla 32-bit planlanmıştı; kullanıcı düzeltmesiyle (2026-12-26) tüm çekirdek 64-bit olarak kuruldu.

## Şu an ne çalışıyor?

- GRUB (Multiboot 1) → 32-bit korumalı mod girişi → kendi sayfa tabloları → **x86_64 long mode**
- VGA metin çıkışı (80×25, kaydırma, imleç) + COM1 seri çıkış/giriş
- GDT (çekirdek/kullanıcı segmentleri + 64-bit TSS) ve IDT (32 istisna + 16 IRQ)
- 8259 PIC yeniden eşleme, PIT 100 Hz zamanlayıcı, PS/2 klavye (IRQ1, ring buffer)
- Fiziksel bellek yöneticisi (Multiboot bellek haritası, bitmap, bitişik sayfa ayırma)
- 4 seviyeli sayfalama: ilk 1 GiB 2 MiB büyük sayfalarla kimlik eşlemeli; dinamik VMM ile 4 KiB/2 MiB eşleme, `vmm_map`/`vmm_unmap`/`vmm_protect`, büyük sayfa bölme, TLB yenileme ve NX
- Fiziksel bellek yöneticisi: 4 KiB sayfa, hizalı bitişik ayırma (`pmm_alloc_contiguous_aligned`)
- Çekirdek yığın (heap) ayırıcısı: `kmalloc`/`kzalloc`/`kfree`, bölme + birleştirme; 64 KiB sanal pencerede başlar ve VMM ile 4 KiB sayfa eşleyerek büyür (64 MiB üst sınır)
- İstisna dökümü ve `kpanic`: çekirdek sayfa hatasında CR2/erişim nedeni/mevcut eşleme dökümü, ring-3 hatasında yalnız süreci sonlandırma; `#DF` için ayrı IST yığını
- **VFS ve Zerofs initramfs:**
  - `kernel/fs/vfs.c`: düğüm ağacı, mutlak/göreli yol çözümleme (`.` ve `..`), `stat`, `getcwd` için yol kurma
  - `kernel/fs/zerofs.c`: çekirdeğe gömülü salt okunur Zerofs imajını (`scripts/mkzerofs.py`, `scripts/embed_blob.py`) ayrıştırıp düğüm ağacına yükler; dosya baytları imajdan kopyalanmadan gösterilir
  - `kernel/fs/fsmount.c`: bölümün ilk sektör sihrine göre Zerofs (salt okunur) veya ZRWFS (yazılabilir) bağlama dağıtıcısı
  - `kernel/fs/zrwfs.c`: 512 baytlık sektörler üzerinde yazılabilir ZRWFS1 dosya sistemi — süperblok, 16 girişlik tablo, dosya başına 3584 baytlık sabit yuvalar; `O_CREAT`/`O_TRUNC`/append/yazma, `unlink` ve aynı dizin içi `rename` veri ve metadata sektörlerini blok aygıtına geri yazar, açık fd'leri korur, yeniden mount kalıcıdır
  - `kernel/fs/file.c`: başvuru sayımlı dosya tanımlayıcı nesneleri (`struct file`); görev başına 16 fd, 0/1/2 konsol akışları, `fork` ile paylaşılan açık dosya konumu (offset)
  - initramfs: `/bin/{init,child,sh,cat,ls}`, `/etc/{motd,version}`, `/readme.txt`
- **ATA sürücüsü ve disk mount:**
  - `kernel/drivers/ata.c`: primary bus ATA sürücüsü — IDENTIFY (model/sektör sayısı), LBA28 sektör okuma/yazma + FLUSH CACHE, PCI bus-master DMA (IRQ14, hata/zaman aşımında PIO yedeği), MBR/GPT bölüm tablosu ayrıştırma
  - `kernel/drivers/ramdisk.c`: 64 KiB (128 sektör) geçici RAM disk; sektör okuma/yazma API'si ve `/dev/ram0` bayt aygıtı (`O_TRUNC` sıfırlar)
  - `kernel/drivers/block.c`: 512 baytlık sektör tabanlı blok aygıt katmanı — RAM disk ve ATA disklerini adlandırılmış aygıtlar (`ram0`, `ata0`, `ata1`) olarak kaydeder, sınır denetimli `block_read`/`block_write` sunar
  - Önyüklemede ilk ATA diskin MBR'i taranır, 0x83 (Linux) bölümündeki Zerofs imajı belleğe okunup `/disk` altına bağlanır (`zerofs_mount_first_partition`); disk yoksa atlanır
  - Test diski `scripts/mkdiskimg.py` ile üretilir (iki Zerofs MBR bölümü + yazılabilir ZRWFS bölümü, toplam 384 sektör) ve QEMU'da primary master olarak bağlanır (`make test` kapsamında; `init` ZRWFS bölümünü mount edip oluşturma, append, kapasite, truncate, rename/unlink ve yeniden mount testlerini koşar)
- **Süreçler ve kullanıcı alanı:**
  - görev başına özel PML4 (kullanıcı yuvaları 1..255, çekirdek yuvaları paylaşımlı), 16 KiB çekirdek yığını ve TSS `rsp0`
  - ELF64 yükleyici; VFS'teki `/bin/*` ikilileri (ayrı sayfa hizalı RX/RO/RW segmentleri, kullanıcı yığını); `exec`/`execve` dosya yolunu çözer, `argv`'yi yeni kullanıcı yığınına yazar, `main(argc, argv)` alır
  - `int 0x80` sistem çağrıları: `exit`, `read`, `write`, `fork`, `exec`, `waitpid`, `getpid`, `getppid`, `yield`, `sleep`, `ticks`, `brk`, `mmap`, `munmap`, `open`, `close`, `lseek`, `stat`, `getdents`, `chdir`, `getcwd`; kullanıcı bellek kopyaları sayfa izinleri denetlenerek yapılır
  - yuvarlak-robin zamanlayıcı: PIT kesmesiyle ring-3 öncelikli zamanlama (2 tick dilim), `fork` için adres alanı kopyalama ve fd/cwd paylaşımı, `exec` ile görüntü değiştirme, `waitpid` ile zombi toplama
- **Kullanıcı alanı araçları:**
  - `/bin/sh`: satır düzenlemeli (backspace, Ctrl+C ile satır iptali) kullanıcı kabuğu; `cd`, `pwd`, `echo`, `help`, `exit` yerleşikleri; harici komutları `/bin/<ad>` veya yol verilerek `fork` + `execve` + `waitpid` ile çalıştırır (yönlendirme, boru, glob, iş denetimi henüz yok)
  - `/bin/cat`, `/bin/ls`, `/bin/init`, `/bin/child`
- Çekirdek görevi (PID 0): VGA klavye ve seri port üzerinden komutlar; `init` komutu `/bin/init` kullanıcı init'ini PID 1 olarak başlatır ve bekler; `sh` veya `run sh` kullanıcı kabuğunu açar
- **zbash**: çekirdeğe gömülü, süreç gerektirmeyen Bash uyumlu betik kabuğu
  - değişkenler, tırnaklar, genişletmeler, `$((...))`, `$(...)`, konum parametreleri
  - `if/elif/else/fi`, `for`, `while`, `until`, fonksiyonlar, `local`, `break/continue/return`
  - `&&`, `||`, `!`, `{ ...; }`, `( ... )`, borular, RAM dosyası yönlendirmeleri (`> >> <`), cwd'ye göre göreli yollar
  - RAM katmanı: geçici dosya ve dizinler (`mkdir`, `rmdir`, `rm`, `touch`, `cp`, `cp -r`, `mv`), VFS salt okunur örtüsü; RAM+VFS üzerinde glob genişletme (`*`, `?`, `[...]`); zbash içinde `/dev/null` (yazım atılır, okuma boş); kullanıcı alanı VFS `read` çağrısında `/dev/zero` sıfır bayt üretir
  - yerleşikler: `echo`, `printf`, `test`/`[`, `set`, `unset`, `export`, `read` (etkileşimli `-p` dahil), `shift`, `eval`, `source`/`.`, `local`, `exit`, `return`, `break`, `continue`, `cd`, `pwd`, `mkdir`, `rmdir`, `rm`, `touch`, `cp`, `mv`
  - yardımcılar: `cat`, `ls`, `wc`, `tr`, `grep`, `head`, `tail`, `sort`, `uniq`
  - etkileşimli satır düzenleyici (ok/Home/End/Delete, Ctrl+A/E/B/F/U/K/W/D/L/C), 16 komutluk geçmiş (Yukarı/Aşağı, Ctrl+P/N), sekme ile komut ve RAM+VFS yol tamamlama; PS/2 klavye sürücüsü ok tuşları, Ctrl+ok ve Ctrl harflerini ANSI dizilerine çevirir
- Çekirdek komutları (zbash geri çağrısıyla): `help`, `info`, `mem`, `memtest`, `vmmtest`, `disk`, `disktest`, `init`, `sh`, `run <ad>`, `ps`, `uptime`, `clear`, `version`, `reboot`, `halt`

Ayrıntılar ve desteklenmeyen Bash özellikleri: [`docs/BASH.md`](docs/BASH.md).

## Derleme ve çalıştırma

Gereksinimler (Fedora'da hazır): `gcc`, `ld`, `grub2-mkrescue`, `xorriso`, `mtools`, `qemu-system-x86_64`.

```bash
cd ~/Projects/zerOS

make              # build/zeros.iso üretir
make run          # QEMU penceresi + seri konsol (gerçek VGA metin ekranı)
make run-headless # ekransız, seri konsol terminalde
make test         # seri + VMM/heap + VFS/disk/ring-3 init + kullanıcı sh + PS/2 klavye + zbash testleri
make clean
```

Seri konsola komut beslemek için:

```bash
(sleep 0.6; printf 'info\nmemtest\ninit\nreboot\n') | \
  qemu-system-x86_64 -cdrom build/zeros.iso -m 64M \
  -serial stdio -monitor none -display none -no-reboot
```

## Depo düzeni

```
boot/grub/grub.cfg          GRUB menü girdisi
linker.ld                   1 MiB'e bağlanan ELF64 kernel
Makefile                    derleme, ISO, QEMU ve test hedefleri
include/zeros/              çekirdek/kullanıcı ortak ABI: sistem çağrıları, adres düzeni
docs/ARCHITECTURE.md        çekirdek mimarisi ve Linux benzerliği
docs/BASH.md                zbash dil kapsamı, yerleşikler ve sınırlar
docs/ROADMAP.md             sürüm yol haritası (kullanıcı alanı, VFS, ZWM)
scripts/test.sh             uçtan uca duman testi
scripts/test-keyboard.py    PS/2 klavye testi (QEMU sendkey)
scripts/test-bash.sh        zbash dil testi (seri konsol)
scripts/mkzerofs.py         initramfs ağacını Zerofs imajına paketleyen üretici
scripts/mkdiskimg.py         Zerofs imajını MBR'li ham disk imajına saran üretici (test diski)
scripts/embed_blob.py       ikili blob'u (Zerofs imajı) çekirdeğe gömen üretici
initramfs/                  imaja giren metin dosyaları (/etc/motd, /etc/version, /readme.txt)
diskfiles/                  test diskine giren dosyalar (/disk altına bağlanır)
kernel/zerox.c              kernel_main ve önyükleme sırası
kernel/shell.c              etkileşimli kabuk (zbash + çekirdek komutları)
kernel/zbash/               zbash ayrıştırıcı, genişletme, yürütücü, yerleşikler
kernel/fs/                  VFS düğüm ağacı, Zerofs imaj ayrıştırıcı, ZRWFS yazılabilir dosya sistemi, mount dağıtıcı, dosya tanımlayıcı nesneleri
kernel/arch/x86_64/         boot.S, ISR kütükleri, GDT, IDT, PIC, PIT, klavye,
                            seri, VGA, sayfalama
kernel/drivers/             birleşik konsol (VGA + seri), ATA (DMA/PIO), RAM disk ve blok aygıt katmanı
kernel/mm/                  PMM (bitmap), VMM (dinamik sayfa tabloları + adres alanları), kheap
kernel/proc/                görevler, fd/cwd, zamanlayıcı, ELF64 yükleyici, sistem çağrıları
userland/                   freestanding init/child/sh/cat/ls, crt0, syscall ve mini libc
userland/user.ld            kullanıcı programlarını 0x8000000000'e bağlayan linker betiği
kernel/lib/                 string ve kprintf
kernel/drivers/             birleşik konsol (VGA + seri)
kernel/include/zerox/       başlıklar
```

## Bilinen sınırlar (0.1.0-alpha)

- Kimlik eşlemesi ilk 1 GiB'yi 2 MiB sayfalarla kapsar; dinamik VMM bu tablolar üzerinde 4 KiB eşleme yapabilir, PMM 512 MiB'a kadar izler. Çekirdek henüz yüksek yarıya (higher-half) taşınmadı.
- Initramfs ve MBR/GPT'deki Zerofs bölümleri (`/disk`, mount syscall ile ek yollar) salt okunurdur. ZRWFS1 yazılabilir disk dosya sistemidir (düz kök dizin, 16 dosya, dosya başına 3584 bayt); `mount` syscall ile bağlanır, yazma/truncate/`unlink`/`rename` sektörleri hemen diske geri yazar; açık fd'li dosyaların yuvaları yeniden kullanılmaz. Alt dizin, journal ve aynı bölümün eşzamanlı iki yazılabilir mount'u yoktur. Yazılabilir `/tmp` ramfs (dosya başına 1 MiB) ve 64 KiB'lik `/dev/ram0` RAM disk aygıtı kalıcı değildir. Ağ ve terminal pencere yöneticisi henüz yok. ATA sürücüsü LBA28 (128 GiB'e kadar), primary bus ve tek sektörlük DMA tamponuyla sınırlıdır; DMA başarısız olursa PIO'ya düşer.
- Seri giriş anketle (polling) okunur; klavye kesmeyle gelir. Kullanıcı `read(0, ...)` giriş beklerken süreç `proc_sleep` ile uyur, böylece diğer kullanıcı görevleri çalışmaya devam eder.
- Kheap 64 KiB sanal pencerede başlar ve talep geldikçe VMM ile büyür; hazırda bekleyen sayfa havuzu veya slab önbellek yoktur, büyüyen heap sayfaları geri verilmez.
- Çekirdek hâlâ 1 MiB'de kimlik eşlemeli çalışır; yüksek yarıya (higher-half) taşınmadı. Düşük 1 GiB eşlemesi kullanıcı adres alanlarına süpervizör olarak paylaştırılır, ring 3 erişemez.
- Talep üzerine sayfalama ve copy-on-write yoktur: `fork` kullanıcı sayfalarını istekli (eager) kopyalar, `brk`/`mmap` sayfaları önceden eşler. Ring-3 sayfa hatası yalnız süreci sonlandırır; çekirdek sayfa hatası tanılama sonrası `kpanic` eder.
- Kullanıcı alanında 16 fd vardır (0/1/2 konsol); `open`/`read`/`lseek`/`stat`/`getdents`/`chdir`/`getcwd` VFS üzerinde çalışır; salt okunur düğümlere yazma `-ZE_ROFS`, ZRWFS dosya kapasitesi aşımı `-ZE_NOSPC` döner. `execve` en fazla 16 argüman, 128 bayt/argüman kabul eder.
- `/bin/sh` kullanıcı kabuğu basit tutuldu: tırnak, değişken, yönlendirme, boru, glob ve arka plan işi yoktur; yalnız boşlukla ayrılmış sözcükler, yerleşikler ve `/bin` harici komutları vardır. Gelişmiş betik dili hâlâ çekirdek içindeki zbash'tır; komutları PID 0 kabuğunda yürütülür, RAM dosyalarını ve cwd'yi kullanır. Kalıcı yazılabilir dosya sistemi (RAM katmanı oturumluktur, VFS salt okunurdur) ve kullanıcı alanına taşınmış zbash henüz yoktur.

Ayrıntılı tasarım ve sonraki adımlar: [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md), [`docs/ROADMAP.md`](docs/ROADMAP.md).
