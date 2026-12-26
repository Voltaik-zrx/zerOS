# ZerOS

Sıfırdan yazılan, Unix/Linux mimarisine benzeyen, **terminal tabanlı** ve aşırı düşük donanımlı cihazları hedefleyen işletim sistemi.

Çekirdeğin adı **Zerox**. Depo şu anda **Zerox 0.1.0** çekirdeğini içeriyor: x86_64 long mode'da açılan, kesmeli, bellek yöneticili, etkileşimli çekirdek kabuğuna ve Bash uyumlu **zbash** betik diline sahip bir çekirdek.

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
- İstisna dökümü ve `kpanic`: sayfa hatasında CR2/erişim nedeni/mevcut eşleme dökümü, `#DF` için ayrı IST yığını
- Çekirdek kabuğu: VGA klavye ve seri port üzerinden komutlar
- **zbash**: çekirdeğe gömülü, süreç gerektirmeyen Bash uyumlu betik kabuğu
  - değişkenler, tırnaklar, genişletmeler, `$((...))`, `$(...)`, konum parametreleri
  - `if/elif/else/fi`, `for`, `while`, `until`, fonksiyonlar, `local`, `break/continue/return`
  - `&&`, `||`, `!`, `{ ...; }`, `( ... )`, borular, RAM dosyası yönlendirmeleri (`> >> <`)
  - yerleşikler: `echo`, `printf`, `test`/`[`, `set`, `unset`, `export`, `read`, `shift`, `eval`, `source`/`.`, `local`, `exit`, `return`, `break`, `continue`
  - boru yardımcıları: `cat`, `wc`, `tr`, `grep`, `head`
- Çekirdek komutları (zbash geri çağrısıyla): `help`, `info`, `mem`, `memtest`, `vmmtest`, `uptime`, `clear`, `version`, `reboot`, `halt`

Ayrıntılar ve desteklenmeyen Bash özellikleri: [`docs/BASH.md`](docs/BASH.md).

## Derleme ve çalıştırma

Gereksinimler (Fedora'da hazır): `gcc`, `ld`, `grub2-mkrescue`, `xorriso`, `mtools`, `qemu-system-x86_64`.

```bash
cd ~/Projects/zerOS

make              # build/zeros.iso üretir
make run          # QEMU penceresi + seri konsol (gerçek VGA metin ekranı)
make run-headless # ekransız, seri konsol terminalde
make test         # seri + VMM/heap + PS/2 klavye + zbash uçtan uca testleri
make clean
```

Seri konsola komut beslemek için:

```bash
(sleep 0.6; printf 'info\nmemtest\nreboot\n') | \
  qemu-system-x86_64 -cdrom build/zeros.iso -m 64M \
  -serial stdio -monitor none -display none -no-reboot
```

## Depo düzeni

```
boot/grub/grub.cfg          GRUB menü girdisi
linker.ld                   1 MiB'e bağlanan ELF64 kernel
Makefile                    derleme, ISO, QEMU ve test hedefleri
docs/ARCHITECTURE.md        çekirdek mimarisi ve Linux benzerliği
docs/BASH.md                zbash dil kapsamı, yerleşikler ve sınırlar
docs/ROADMAP.md             sürüm yol haritası (kullanıcı alanı, VFS, ZWM)
scripts/test.sh             uçtan uca duman testi
scripts/test-keyboard.py    PS/2 klavye testi (QEMU sendkey)
scripts/test-bash.sh        zbash dil testi (seri konsol)
kernel/zerox.c              kernel_main ve önyükleme sırası
kernel/shell.c              etkileşimli kabuk (zbash + çekirdek komutları)
kernel/zbash/               zbash ayrıştırıcı, genişletme, yürütücü, yerleşikler
kernel/arch/x86_64/         boot.S, ISR kütükleri, GDT, IDT, PIC, PIT, klavye,
                            seri, VGA, sayfalama
kernel/mm/                  PMM (bitmap), VMM (dinamik sayfa tabloları), kheap
kernel/lib/                 string ve kprintf
kernel/drivers/             birleşik konsol (VGA + seri)
kernel/include/zerox/       başlıklar
```

## Bilinen sınırlar (0.1.0)

- Kimlik eşlemesi ilk 1 GiB'yi 2 MiB sayfalarla kapsar; dinamik VMM bu tablolar üzerinde 4 KiB eşleme yapabilir, PMM 512 MiB'a kadar izler. Çekirdek henüz yüksek yarıya (higher-half) taşınmadı.
- Talep üzerine sayfalama (demand paging), copy-on-write ve kullanıcı adres alanları yok; `#PF` şu an tanılama sonrası `kpanic` eder.
- Kullanıcı alanı (ring 3), sistem çağrıları, süreçler ve zamanlayıcı hazır değil; GDT/TSS altyapısı bunun için hazır.
- Dosya sistemi, disk sürücüsü, ağ ve terminal pencere yöneticisi henüz yok.
- Seri giriş anketle (polling) okunur; klavye kesmeyle gelir.
- Kheap 64 KiB sanal pencerede başlar ve talep geldikçe VMM ile büyür; hazırda bekleyen sayfa havuzu veya slab önbellek yoktur, büyüyen heap sayfaları geri verilmez.
- zbash komutları çekirdek içinde yürütülür; harici program, gerçek dosya sistemi, arka plan işi, here-doc ve glob yoktur. Yönlendirme dosyaları oturumluk RAM dosyalarıdır.

Ayrıntılı tasarım ve sonraki adımlar: [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md), [`docs/ROADMAP.md`](docs/ROADMAP.md).
