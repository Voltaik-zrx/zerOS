# ZerOS 0.1.0-alpha — ilk Alpha sürümü

ZerOS, x86_64 (64-bit long mode) hedefli, terminal tabanlı, düşük RAM'li sistemler için sıfırdan yazılmış Unix benzeri bir işletim sistemidir. Bu ilk Alpha sürümü, **Zerox 0.1.0-alpha** çekirdeğini, kullanıcı alanı araçlarını, **zbash** betik kabuğunu ve **SystemZ 1.1** PID 1 servis yöneticisini bir arada sunar.

## Bu sürümde neler var?

### Çekirdek (Zerox 0.1.0-alpha)
- GRUB Multiboot 1 → x86_64 long mode açılışı; VGA metin ve COM1 seri konsol
- GDT/IDT, PIT 100 Hz zamanlayıcı, PS/2 klavye, 8259 PIC
- PMM, 4 seviyeli sayfalama, dinamik 4 KiB VMM (map/unmap/protect/lookup, 2 MiB bölme, TLB, NX), sanal pencerede büyüyen kheap
- Ring 3 kullanıcı süreçleri: süreç başına PML4, ELF64 yükleyici, `int 0x80` sistem çağrıları, yuvarlak-robin zamanlayıcı, `fork`/`execve`/`waitpid`
- Sinyaller (`kill`, `sigaction`, `sigreturn`), süreç grupları/oturumlar, terminal iş denetimi, pipe'lar, `dup`/`dup2`/`fcntl`
- VFS: salt okunur **Zerofs** initramfs, yazılabilir ramfs (`/tmp`, SystemZ dizinleri), aygıt düğümleri (`/dev/null`, `/dev/zero`, `/dev/ram0`), `/proc` bilgi düğümleri
- Blok katmanı: ATA PIO + PCI bus-master DMA (IRQ14, PIO yedeği), 64 KiB RAM disk, MBR/GPT bölüm ayrıştırma
- Yazılabilir disk dosya sistemi **ZRWFS1**: 16 dosya × 3584 bayt, `O_CREAT`/`O_TRUNC`/append, `unlink`, aynı dizin içi `rename`, açık fd güvenliği, tek yazılabilir mount koruması
- `mount` sistem çağrısı ve `/bin/mount`; UID sahipliği ve izin denetimleri

### Kabuk ve araçlar
- **zbash**: çekirdeğe gömülü Bash uyumlu betik motoru — değişkenler, genişletmeler, aritmetik, komut ikamesi, kontrol akışı, fonksiyonlar, borular, yönlendirmeler, glob, `set -e`/`-u`/`pipefail`, RAM+VFS dosya katmanı, yardımcı komutlar ve etkileşimli satır düzenleyici
- Kullanıcı alanı: `/bin/init`, `/bin/sh`, `/bin/cat`, `/bin/ls`, `/bin/mount`, `/bin/child`

### SystemZ 1.1
- PID 1 servis yöneticisi: `.service` dosyaları, bağımlılık grafiği, `simple`/`notify`/`oneshot` servis tipleri, `Restart` + üstel backoff, `User=` UID düşüşü
- `systemz` / `systemzctl` CLI: `start`, `stop`, `restart`, `status`, `list`, `enable`, `disable`, `journal`, `recover`, `reboot`, `poweroff`, `version`
- Kalıcı `/persist` ZRWFS durumu ve sınırlı kalıcı journal, 64 KiB genel log kotası, 16 KiB log rotasyonu
- Kurtarma kabuğu (`/bin/systemz-recovery`) ve `systemz.recovery=1` çekirdek komut satırı ile kurtarma önyüklemesi

## Kurulum / çalıştırma

Gereksinimler: `gcc`, `ld`, `grub2-mkrescue`, `xorriso`, `mtools`, `qemu-system-x86_64`.

```bash
make            # build/zeros.iso
make run        # QEMU penceresi + seri konsol
make run-headless
make test       # tüm QEMU testleri
```

Yayınlanan ISO'yu QEMU ile denemek için:

```bash
qemu-system-x86_64 -cdrom zeros-v0.1.0-alpha-x86_64.iso \
  -drive file=zeros-disk-v0.1.0-alpha-x86_64.img,format=raw,if=ide,index=0,media=disk,snapshot=on \
  -drive file=zeros-gpt-disk-v0.1.0-alpha-x86_64.img,format=raw,if=ide,index=1,media=disk,snapshot=on \
  -m 64M -serial stdio -display gtk
```

## Bilinen sınırlar
- Çekirdek hâlâ düşük 1 GiB kimlik eşlemesinde çalışır (higher-half taşıma yok); talep üzerine sayfalama/COW ve slab yoktur.
- ZRWFS düz kök dizinlidir; alt dizin, journal/atomik metadata yoktur.
- Ağ, TTY/ANSI terminal katmanı ve terminal pencere yöneticisi (ZWM) henüz yoktur.
- TTY disiplini tam POSIX değildir (arka plan okuması için SIGTTIN eksik).
- SystemZ IPC dosya tabanlıdır; UNIX soketi/FIFO ve paralel boot henüz yoktur.

Bu bir **Alpha** sürümüdür: günlük kullanım için değil, geliştirme ve deneme içindir.
