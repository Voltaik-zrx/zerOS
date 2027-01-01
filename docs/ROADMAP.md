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
- Dil yerleşikleri + `cat`/`tee`/`wc`/`tr`/`grep`/`head`/`tail`/`sort`/`uniq`; dinamik VFS aygıtları stream araçlarına açık; mevcut çekirdek komutları geri çağrıyla korunur
- Çok satırlı devam istemi, Ctrl+C iptali, `scripts/test-bash.sh` ve `make test` kapsamı
- `set -e` (`errexit`) bastırma bağlamlarıyla, `set -u` (`nounset`) değişken/konum/aritmetik denetimiyle, `set -o` listesi ve birleşik `set -eu`/`-euo pipefail`; `IFS` sözcük bölme ve `read` IFS ayırması QEMU testleriyle eklendi (2026-12-30)
- Sonraki adım: M2/M3 ile süreç, dosya tanımlayıcı ve VFS geldiğinde bu dil çekirdeğini kullanıcı alanına taşımak (harici komutlar, gerçek dosyalar, iş kontrolü)

## M1 — Gerçek sanal bellek ve kesme altyapısı (çekirdek çekirdeği tamam; sertleştirme açık)

- [x] Dinamik 4 KiB sayfa tabloları; `vmm_map`/`vmm_map_2m`/`vmm_unmap`/`vmm_protect`/`vmm_lookup`, aralık API'leri, büyük sayfa bölme, TLB yenileme
- [x] EFER.NXE ve sayfa bazlı NX; `vmmtest` ile harita/koruma/TLB/bölme/geri kazanım doğrulaması (`make test`)
- [x] `#DF` için IST1 yığını; sayfa hatasında CR2 + hata nedeni + mevcut eşleme dökümü
- [ ] Çekirdeği yüksek yarıya taşıma (higher-half), fiziksel belleğe ayrı pencere
- [x] Kullanıcı adres alanı oluşturma/clone/yok etme (`vmm_create_as`/`vmm_clone_as`/`vmm_destroy_as`, istekli sayfa kopyası)
- [ ] Talep üzerine (demand) sayfalama ve copy-on-write
- [ ] Sayfa hatasını talep üzerine çözme (ring-3 hatası süreci sonlandırır, çekirdek hatası tanılama + `kpanic`)
- [x] Kheap'i sayfa tabanlı büyüyen bir ayırıcıya çevirme (sanal pencere + VMM ile talep üzerine büyüme, `memtest` 512 KiB genişleme testi)
- [ ] Slab önbellekleri ve isteğe bağlı heap sayfası geri verme

## M2 — Kullanıcı alanı, süreçler ve sistem çağrıları (çekirdek tarafı tamamlandı, 2026-12-26)

- [x] Ring 3'e ilk sıçrama: ELF64 yükleyici, görev başına PML4, TSS `rsp0`, `iretq` ile kullanıcı girişi
- [x] `int 0x80` sistem çağrısı ABI'si: `exit`, `read`, `write`, `fork`, `exec`, `waitpid`, `getpid`, `getppid`, `yield`, `sleep`, `ticks`, `brk`, `mmap`, `munmap` (ileride `open`/VFS)
- [x] Görev yapısı, 16 KiB çekirdek yığını, `swtch` bağlam değiştirme, PIT ile ring-3 öncelikli yuvarlak-robin zamanlayıcı
- [x] `fork` (adres alanı istekli kopya), `exec` (gömülü program görüntüsü), `waitpid`, zombi toplama, hata izolasyonu
- [x] PID 1 SystemZ init (aşağıda) ve gömülü `/bin/init` (fork/exec/wait/brk/mmap/sleep/zamanlayıcı öncelik testleri) + `child`; `init`/`run [args]`/`ps` çekirdek komutları
- [x] Temel dosya tanımlayıcı tablosu (16 fd, refcount'lu açık dosya nesneleri) ve kullanıcı kabuğu `sh` M3'ün ilk diliminde tamamlandı
- [x] `dup`/`dup2`/`fcntl` (`F_DUPFD`, descriptor flags, `FD_CLOEXEC`; QEMU ring-3 regresyon testleri, 2026-12-27)
- [x] Anonim süreçler arası pipe (`pipe`, bloklanan read/write, EOF, `EPIPE`, bounded ring buffer; QEMU ring-3 testli, 2026-12-27)
- [ ] Sinyaller, süreç grubu/oturum ve shell iş denetimi (caught handler, güvenli `sigreturn`, interruptible waits, group signal, terminal foreground owner, SIGSTOP/SIGTSTP/SIGCONT, `waitpid` stop raporu ve `/bin/sh` `jobs`/`fg`/`bg`/`&` desteği eklendi; arka plan terminal okuması için SIGTTIN ve tam POSIX TTY disiplinleri eksik)

## M3 — VFS ve Zerofs (ilk dilim tamamlandı, 2026-12-26)

- [x] VFS düğüm ağacı, mutlak/göreli yol çözümleme (`.`/`..`), `vfs_read_node`, `vfs_build_path`
- [x] Salt okunur **Zerofs** initramfs imajı (`scripts/mkzerofs.py` + `scripts/embed_blob.py`), önyüklemede ayrıştırma; `/bin/{init,child,sh,cat,ls}`, `/etc/{motd,version}`, `/readme.txt`
- [x] Görev başına `fds[16]` + `cwd`; başvuru sayımlı `struct file`; fork'ta paylaşılan offset, exec'te korunan fd/cwd; konsol fd 0/1/2
- [x] Sistem çağrıları: `open`, `close`, `lseek`, `stat`, `getdents`, `chdir`, `getcwd`; `exec`/`execve` ile dosyadan yükleme ve `argc`/`argv` aktarımı; giriş bekleyen konsol okuması `proc_sleep` ile zamanlayıcı dostu
- [x] Kullanıcı alanı: `/bin/init` VFS/fd/cwd/argv/pipe testleri, `/bin/sh` satır düzenlemeli kullanıcı kabuğu (yerleşikler + harici `fork`/`execve`/`waitpid` ve iki komutlu pipeline), `/bin/cat`, `/bin/ls`
- [x] ATA PIO sürücüsü (primary bus, IDENTIFY, LBA28 okuma/yazma/flush, anketli) ve MBR bölüm ayrıştırma (2026-12-26); ilk ATA diskin 0x83 bölümündeki Zerofs imajı önyüklemede `/disk`'e bağlanır; `disk`/`disktest` çekirdek komutları, QEMU test diski (`scripts/mkdiskimg.py`)
- [x] Mount syscall + `/bin/mount DRIVE PARTITION MOUNTPOINT`; farklı MBR bölümünü kullanıcı alanından ayrı VFS yoluna bağlama (QEMU ring-3 testi)
- [x] MBR primary bölümlerini listeleme ve kullanıcı alanından bölüm 2’yi ayrı VFS yoluna bağlama (QEMU test diski iki Zerofs bölümü içerir)
- [x] GPT header/table CRC doğrulaması, 128 girdiye kadar GPT bölüm seçimi ve ikinci QEMU diskinden kullanıcı alanı mount testi
- [x] `/proc/uptime`, `/proc/meminfo`, `/proc/partitions` salt okunur bilgi düğümleri; ring-3 okuma testi
- [x] `/dev/null` ve `/dev/zero` aygıt düğümleri (okuma davranışı ring-3 testli)
- [x] `/tmp` altında yazılabilir ramfs; `O_CREAT`/`O_TRUNC`/append ve ring-3 read/write testleri (dosya başına 1 MiB sınır)
- [x] IRQ14 ve PCI bus-master DMA tabanlı ATA (PIO yedeği; QEMU `disktest` DMA doğrulamalı)
- [x] 64 KiB RAM disk (`/dev/ram0`, bayt erişimi, `O_TRUNC` sıfırlama ve sınır testleri; sektör API'si)
- [x] Blok aygıt katmanı (`ram0`, `ata0`, `ata1`; sınır denetimli 512 baytlık sektör G/Ç, RAM disk öz testi; Zerofs disk mount'u bu katmandan okur)
- [x] Yazılabilir disk dosya sistemi (ZRWFS1: 512 baytlık sektörler, süperblok + 16 girişlik tablo + dosya başına 7 sektörlük sabit yuva; `mount` sihre göre Zerofs/ZRWFS seçer, `O_CREAT`/`O_TRUNC`/append/yazma disk sektörlerine geri yazar; ring-3 mount, kapasite ve yeniden mount kalıcılık testleri)
- [x] ZRWFS bölüm başına tek yazılabilir mount denetimi (`-ZE_BUSY`, ring-3 ve SystemZ QEMU kapsamı)
- [x] `rename` syscall'u: yazılabilir, mount edilmemiş ramfs dizininde normal dosya adlandırma (hedef değiştirme, açık fd koruması, `-ZE_*` hataları; ring-3 QEMU testi)
- [x] ZRWFS `unlink` ve aynı dizin içi `rename`: giriş tablosu kalıcı güncelleme, hedef değiştirme, açık fd'li yuvaların yeniden kullanılmaması ve hata durumunda metadata geri alma (ring-3 QEMU testi)
- [ ] Dosya sistemi sertleştirme: ZRWFS alt dizinleri ve atomik metadata güncellemesi

## M3.5 — SystemZ PID 1 init ve servis yöneticisi (SystemZ 1.1 tamamlandı, 2026-12-29)

- [x] Kullanıcı alanı PID 1 `systemz-init`: `[Service]` `.service` ayrıştırma/doğrulama, dizinler (`/etc/systemz/services`, `/var/log/systemz`, `/run/systemz/ipc`), `/persist` ZRWFS mount ve kalıcı `sz-<id>.en` enable/disable durumu, servis dizini yoksa kurtarma modu altyapısı
- [x] Supervisor: STOPPED/STARTING/RUNNING/STOPPING/FAILED, PID/çıkış kodu/sinyal/restart sayacı, `Restart=no|on-failure|always`, 5/30 s restart storm sınırı, 1 s start/stop timeout → SIGKILL, `ExecStop`, `setpgid` süreç grubu, yetim toplama
- [x] Bağımlılık grafiği (`After`/`Requires`/`Wants`), döngü algılama, bağımlılık sırasına göre boot, eksik/başarısız zorunlu bağımlılık raporu, takılan servislerin boot'u kilitlememesi
- [x] Dosya tabanlı IPC (`/run/systemz/ipc/<pid>.req|.res`, token eşleşmesi, bozuk/yetkisiz istek reddi), `systemz`/`systemzctl` CLI: `start|stop|restart|status|list|enable|disable|reboot|poweroff`
- [x] Pipe tabanlı stdout/stderr yakalama, nonblocking pipe read (`ZO_NONBLOCK`), SystemZ kendi logu, 16 KiB log rotasyonu (`.log.old`), log yazma hatasında güvenli devam
- [x] Çekirdek desteği: `SYS_REBOOT`/`SYS_POWEROFF` (yalnız PID 1), yetimlerin PID 1'e reparent edilmesi, PID 1 süreç görünürlüğü, `/run/systemz/ipc` + `/var/log/systemz` ramfs, `run <name> [args...]`, `systemz` PID 1 boot akışı
- [x] `scripts/test-systemz.sh` QEMU testleri: PID 1 boot, servis yaşam döngüsü, restart/storm, stop timeout, bağımlılık sırası/hatası, döngü, geçersiz config, IPC bozuk/yetkisiz, log/rotasyon, console akışı, enable/disable persist ve reboot/poweroff
- [x] SystemZ 1.1 sürümü (`version`/`--version`), IPC `.req`/`.res` temizliği ve sahipsiz/eski dosya TTL süpürmesi, istek sahibi PID/token doğrulaması
- [x] `User=` ile servis UID düşüşü ve root gerektiren komutlarda (`start`/`stop`/`restart`/`enable`/`disable`/`recover`/`reboot`/`poweroff`) UID tabanlı yetki denetimi; `status`/`list`/`version` herkese açık
- [x] `Type=notify` readiness protokolü (`/run/systemz/notify/<pid>.ready`, `READY=1`, `notify ready`, timeout `start timeout`) ve `Type=oneshot` / `RemainAfterExit` yaşam döngüsü
- [x] `systemz-recovery` root kurtarma kabuğu, `systemz recover` IPC komutu, kurtarma modunda otomatik başlatma ve konsol sahiplenme/devri
- [x] Genişletilmiş `scripts/test-systemz.sh` QEMU testleri: sürüm, notify/oneshot, UID yetkileri, IPC temizliği, kurtarma kabuğu ve konsol dönüşü
- [x] `RestartDelay` exponential backoff ve `RestartDelayMax` üst sınırı (varsayılan 60000 ms, 0..600000 aralığı, `RestartDelay=0` sabit sıfır, pencere/elle başlatmada sıfırlama, `restart scheduled delay=<ms>` logu) ve QEMU backoff testi
- [x] `/persist/sz-journal.log` sınırlı (1400 bayt, en yeni tam satırlar) kalıcı SystemZ olay günlüğü, `systemz journal` CLI komutu, boot işaretçisi ve reboot sonrası kalıcılık QEMU testi
- [x] `/var/log/systemz` için 64 KiB genel log kotası (öncelikle diğer servislerin en büyük `.log.old`/`.log` dosyaları sıfırlanır), üç spam servisiyle QEMU kota testi
- [x] Multiboot `/proc/cmdline` içindeki tam `systemz.recovery=1` token'ıyla servisleri atlayıp kurtarma kabuğuna girme; standart ISO'yu koruyan `make recovery-iso` ve QEMU boot testi
- [x] `systemz journal [PAGE]`: 10 satırlık sayfalar, sayfa/toplam başlığı ve geçersiz sayfa denetimi; ring-3 QEMU CLI testi
- [ ] Sıradaki SystemZ adımları: UNIX soketi/FIFO tabanlı IPC (PID dosyası birikimini kalıcı olarak kaldırmak), boot sırasının paralelleştirilmesi ve kurtarma kabuğunda daha zengin komutlar

### Sonraki küçük aşama — terminal job-control sağlamlaştırması

`/bin/sh` tek `|` ile iki komut çalıştırıyor; ardışık/çok aşamalı boru ve stderr yönlendirme yok. Caught handler'lar kernel kayıt çerçevesi + `sigreturn` trampoline ile dönüyor; pending sinyal `waitpid`, pipe ve console beklemelerini `-ZE_INTR` ile kesebiliyor. `kill(0, sig)` ve `kill(-pgid, sig)` process group'a gönderim yapıyor. Ctrl+Z foreground group'u durduruyor; `waitpid` stop durumunu options ile raporluyor; `jobs`, `bg`, `fg` ve `&` çalışıyor. Sıradaki küçük iş arka plan terminal okumasını SIGTTIN ile engellemek ve job notification davranışını iyileştirmek.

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
