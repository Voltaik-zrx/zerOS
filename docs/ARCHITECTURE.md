# Zerox mimarisi

Zerox, Linux'un katmanlı yapısını örnek alan monolitik bir çekirdektir. Amaç, aşırı düşük donanımlı x86_64 makinelerde (16–64 MiB RAM sınıfı) terminal tabanlı bir işletim sistemi çalıştırmak. Çekirdek küçük tutulur; pencere yöneticisi ve kabuk kullanıcı alanında çalışacaktır.

## Linux benzerliği

| Linux katmanı | Zerox karşılığı (hedef) |
|---|---|
| `arch/x86/` | `kernel/arch/x86_64/` — boot, GDT/IDT, PIC/PIT, sayfalama, sürücüler |
| `mm/` | `kernel/mm/pmm.c`, `kheap.c`; ileride VMM ve slab |
| `kernel/` (sched, fork, signal) | ileride `kernel/sched/`, ring 3 görevler |
| `fs/` | ileride VFS + Zerofs (salt okunur başlangıç) |
| `drivers/` | `kernel/drivers/` — konsol; ileride ATA/klavye/seri sürücüleri |
| `lib/` | `kernel/lib/` — `string`, `kprintf` |
| kabuk / betik dili | `kernel/zbash/` — şimdilik çekirdek içi; ileride kullanıcı alanına taşınacak |
| kullanıcı alanı (`init`, kabuk, WM) | ileride `userland/`; `zwm` terminal pencere yöneticisi |

Monolitik çekirdek tercih edildi: düşük RAM'de modül yükleme ve dinamik bağlama maliyeti yok, hata ayıklama basit. Sürücüler derleme zamanında çekirdeğe bağlanır.

## Önyükleme akışı

1. GRUB, Multiboot 1 başlığıyla `zerox.elf`'i 1 MiB'e yükler ve 32-bit korumalı modda `_start`'a atlar (`eax` = sihirli değer, `ebx` = Multiboot bilgi yapısı).
2. `boot.S` (`.code32`) sihirli değer ve bilgi işaretçisini saklar; BSS'te üç sayfalık `boot_pml4`/`boot_pdpt`/`boot_pd` tablosunu sıfırlar.
3. İlk 1 GiB, 512 adet 2 MiB büyük sayfayla (PSE/PS biti) kimlik eşlenir.
4. PAE (CR4.PAE), EFER.LME, CR3 ve CR0.PG açılır; geçici GDT yüklenip `0x08` 64-bit kod segmentine uzak sıçrama yapılır.
5. `long_mode_start` (`.code64`) veri segmentlerini `0x10` yapar, 32 KiB çekirdek yığınını kurar ve `kernel_main(magic, mbi)` çağırır.

Sayfa tabloları `boot.S` içinde kurulur; `paging.c` yalnızca durumu doğrular ve raporlar. Gelecekte çekirdek yüksek yarıya (higher-half) taşındığında bu tablolar dinamik VMM ile değiştirilecek.

## Bellek düzeni

| Aralık | Kullanım |
|---|---|
| `0x000000–0x0FFFFF` | BIOS/EBDA/VGA/gerçek mod artıkları — PMM'de rezerve |
| `0x100000–_kernel_end` | Çekirdek görüntüsü, BSS (boot sayfa tabloları, yığın, PMM bitmap) |
| `_kernel_end` sonrası | PMM'nin bitişik olarak ayırdığı kheap bölgesi (en fazla 16 MiB) |
| Kalan kullanılabilir sayfalar | PMM havuzu (512 MiB'a kadar izlenir) |

- **PMM:** Multiboot bellek haritasındaki `type == 1` bölgeleri 4 KiB sayfa bitleriyle işaretler. İlk 1 MiB ve çekirdek görüntüsü rezerve edilir. `pmm_alloc_page`, `pmm_alloc_contiguous`, `pmm_free_page`.
- **Kheap:** Önyüklemede kullanılabilir sayfaların ~1/4'ü (en az 64, en fazla 4096 sayfa) tek parça ayrılır. 32 baytlık blok başlıklı first-fit ayırıcı: blok bölme, ileri/geri birleştirme, 16 bayt hizalama, `ZEROHEAP` sihirli sayısıyla bozuk blok denetimi.
- Kimlik eşlemesi 1 GiB olduğundan 512 MiB sınırındaki tüm fiziksel adresler doğrudan erişilebilir.

## CPU ve kesmeler

- **GDT:** 0 boş, `0x08` çekirdek kodu (L=1), `0x10` çekirdek verisi, `0x18` kullanıcı verisi, `0x20` kullanıcı kodu (L=1), `0x28` 64-bit TSS (16 baytlık descriptor). TSS'in `rsp0` alanı ring 3→0 geçişi için 16 KiB çekirdek yığınını gösterir.
- **IDT:** 256 giriş; 0–31 CPU istisnaları, 32–47 8259 PIC IRQ'ları (master `0x20`, slave `0x28`). Kapılar `0x8E` (present, ring 0, interrupt gate).
- **ISR kütükleri:** `isr_stubs.S` her vektör için hata kodu olan/olmayan kısayol üretir; ortak yol 15 GPR'yi `struct regs` düzeninde yığına iter, yığını 16 bayta hizalar, `isr_handler` çağırır ve `iretq` ile döner.
- **Hata:** İstisnalar vektör adı, hata kodu, RIP/CS/RFLAGS, GPR'ler ve sayfa hatasında CR2 dökümüyle `kpanic` eder.
- **Sürücüler:** PIT kanal 0 mod 3, 100 Hz; PS/2 klavye IRQ1 + 256 baytlık ring buffer + US set-1 tuş haritası (Shift destekli); COM1 38400 8N1 anketli giriş/çıkış; VGA 0xB8000 metin tamponu, `0x3D4/0x3D5` imleç.

## Konsol ve kabuk

`console_putc` aynı karakteri VGA'ya ve COM1'e yazar; `\n` seri tarafta `\r\n` olur. Kabuk hem klavye ring buffer'ını hem seri alıcıyı yoklar; başka iş yokken `hlt` ile 100 Hz zamanlayıcı kesmesini bekler. Bu, başsız (headless) testte seri hattan komut beslemeyi ve QEMU `sendkey` ile gerçek PS/2 klavye yolunu ayrı ayrı doğrulamayı mümkün kılar.

Konsol ayrıca iç içe bir **yakalama yığını** (`console_push_sink`/`console_pop_sink`) sunar. Bir yakalayıcı etkinken `console_putc` VGA/seri CRLF dönüşümü yapmadan en üstteki yakalayıcıya yazar; bu sayede `zbash` boru ve komut ikameleri, mevcut çekirdek komutlarının `kprintf` çıktısını da toplayabilir.

### zbash betik motoru

Etkileşimli kabuk (`kernel/shell.c`) satırları 4 KiB biriktirir, `zbash_eval` çağırır ve eksik girdide `> ` devam istemine geçer. Dil çekirdeği (`kernel/zbash/`) proses gerektirmez:

- **Ayrıştırma:** sözcüksel çözümleyici ham sözcükleri ve işleçleri üretir; özyinelemeli iniş ayrıştırıcı AST'yi çağrı başına arena'da kurar. Sözdizimi hataları `ZBASH_ERROR`, kapanmamış yapılar `ZBASH_INCOMPLETE` döndürür.
- **Genişletme:** `zb_expand.c` tırnak kaldırma, değişken/özel parametre genişletmeleri, tırnaksız sözcük bölme, `$(( ))` öncelikli aritmetik değerlendirici ve `$( )` iç içe komut ikamesini yürütür.
- **Yürütme:** `zb_exec.c` listeleri, kısa devreli `&&`/`||`, olumsuzlamayı, ardışık yakalamalı boru hattını, yönlendirmeleri, bileşik komutları, fonksiyon çağrılarını ve akış denetimini işler. Boru aşamaları ve `( )`/`$( )` çağıran kabuğun değişken, fonksiyon, konum parametresi ve akış durumunu klonlayarak alt kabuk benzeri yalıtım sağlar.
- **Durum:** değişkenler, fonksiyonlar (gövde kaynağı çağrıda yeniden ayrıştırılır), fonksiyon başına yerel değişken kareleri, konum parametreleri ve RAM dosyaları `struct zbash` içinde tutulur. RAM dosyaları gerçek dosya sistemi gelene kadar `>`/`>>`/`<` hedefidir.
- **Yerleşikler ve geri çağrı:** `zb_builtins.c` dil yerleşiklerini, `zb_utilcmds.c` minimal boru araçlarını sağlar; tanınmayan komutlar `zbash_command_cb` geri çağrısına düşer (çekirdek kabuğunda `help`, `info`, `mem`, `reboot` vb.).

Dil kapsamı ve bilinçli sınırlar için [`BASH.md`](BASH.md) dosyasına bakın. İleride `zbash` kullanıcı alanına taşındığında konsol yakalama, RAM dosya ve geri çağrı katmanları dosya tanımlayıcıları, borular ve `exec` ile değiştirilecek; ayrıştırıcı/genişletme/yürütücü çekirdeği korunacaktır.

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
