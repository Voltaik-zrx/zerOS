# ZerOS yol haritası

Hedef: aşırı düşük sistemli (16–64 MiB RAM sınıfı) x86_64 makinelerde açılan, Linux mimarisine benzeyen, terminal tabanlı pencere yöneticisine sahip bir işletim sistemi.

## M0 — Açılan 64-bit çekirdek (tamamlandı, 2026-12-26)

- Multiboot 1 ile GRUB'dan 32-bit giriş, kendi tablolarıyla x86_64 long mode'a geçiş
- VGA metin + COM1 seri konsol, `kprintf`, `kpanic`
- GDT + 64-bit TSS, IDT, 48 vektör, istisna dökümü
- 8259 PIC, PIT 100 Hz, PS/2 klavye, seri giriş
- PMM (Multiboot mmap, bitmap, bitişik ayırma), 1 GiB kimlik sayfalama, kheap
- Çekirdek kabuğu ve seri + klavye uçtan uca testleri (`make test`)

## M0.5 — zbash betik dili (tamamlandı, 2026-12-26)

- Çekirdeğe gömülü, süreç gerektirmeyen Bash uyumlu yorumlayıcı (`kernel/zbash/`)
- Değişkenler, tırnak/genişletme, aritmetik `$(( ))`, komut ikamesi `$( )`, konum parametreleri
- `if/elif/else`, `for`, `while`, `until`, fonksiyonlar, `local`, akış denetimi
- `&&`/`||`/`!`, gruplar, alt kabuklar, ardışık yakalamalı borular, RAM dosyası yönlendirmeleri
- Dil yerleşikleri + `cat`/`wc`/`tr`/`grep`/`head`; mevcut çekirdek komutları geri çağrıyla korunur
- Çok satırlı devam istemi, Ctrl+C iptali, `scripts/test-bash.sh` ve `make test` kapsamı
- Sonraki adım: M2/M3 ile süreç, dosya tanımlayıcı ve VFS geldiğinde bu dil çekirdeğini kullanıcı alanına taşımak (harici komutlar, gerçek dosyalar, iş kontrolü)

## M1 — Gerçek sanal bellek ve kesme altyapısı

- Dinamik 4 KiB sayfa tabloları; `vmm_map`/`vmm_unmap`/`vmm_protect`
- Çekirdeği yüksek yarıya taşıma (higher-half), fiziksel belleğe ayrı pencere
- Sayfa hatası işleme, talebe bağlı (demand) sayfalama, copy-on-write temeli
- Ayrılmış kesme yığınları (IST) ve double-fault koruması
- Kheap'i sayfa tabanlı büyüyen bir ayırıcıya çevirme, slab önbellekleri

## M2 — Kullanıcı alanı, süreçler ve sistem çağrıları

- Ring 3'e ilk sıçrama: kullanıcı programı yükleme (ELF64), TSS `rsp0` kullanımı
- `syscall`/`sysret` veya `int 0x80` tabanlı sistem çağrısı ABI'si (read, write, exit, fork, exec, wait, mmap, open...)
- Görev yapısı, çekirdek yığını, bağlam değiştirme, yuvarlak-robin zamanlayıcı (öncelikli)
- `fork`, `exec`, `waitpid`, sinyaller, dosya tanımlayıcı tablosu
- PID 1 (`init`) ve basit kullanıcı kabuğu

## M3 — VFS ve Zerofs

- VFS: mount, dentry/inode benzeri düğümler, dosya tanımlayıcıları, boru (pipe), `/proc` benzeri bilgi düğümleri
- Salt okunur **Zerofs** (basit blok tabanlı, küçük metadata) + ileride yazılabilir sürüm
- ATA PIO sürücüsü, GPT/MBR bölüm ayrıştırma, RAM disk
- initramfs benzeri ilk kullanıcı alanı yükleme

## M4 — Sürücüler ve terminal altyapısı

- Sanal terminaller (TTY), hücre tabanlı ekran tamponu, ANSI kaçış dizisi alt kümesi
- Klavye/seri aygıt dosyaları (`/dev/tty0`, `/dev/console`, `/dev/serial0`)
- Zamanlayıcı ve saat; güç yönetimi (ACPI kapatma/yeniden başlatma)
- Düşük bellek modu: log tamponları, isteğe bağlı SLUB benzeri ayırıcı

## M5 — ZWM: terminal pencere yöneticisi

- Kullanıcı alanında `zwm`: sabit hücre ızgarası, çerçeveli pencereler, odak, bölme, sekme, durum çubuğu
- İstemci/sunucu protokolü (UNIX soketi benzeri), birden çok terminal oturumu
- 80×25 VGA metin moduyla uyumlu, tek renk çifti + vurgu; düşük RAM'de tek süreçli mod
- Kısayollar, pencere taşıma/boyutlandırma, kopyala-yapıştır tamponu
- İlk kullanıcı deneyimi: açılışta `zwm`, içinde `zsh` benzeri kabuk ve temel araçlar

## M6 — Kalite, araçlar ve taşınabilirlik

- Çekirdek içi birim testleri, sanal makine tabanlı regresyonlar, hata ayıklama (GDB stub)
- Kendi derleyici araç zinciri/çapraz derleme veya mevcut LLVM/GCC ile kullanıcı alanı SDK'sı
- AArch64 veya RISC-V portu için mimari bağımsız katmanların ayrılması
- Paketlenmiş imaj üretimi, güncelleme ve kurtarma modu
