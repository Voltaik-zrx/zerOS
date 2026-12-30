# zbash — ZerOS'un Bash uyumlu betik kabuğu

`zbash`, Zerox çekirdeğine gömülü, süreç gerektirmeyen bir Bash alt kümesi yorumlayıcısıdır. Şu anda çekirdek kabuğunun (`kernel/shell.c`) arkasındaki dil motorudur: etkileşimli satırlar ve `eval`/`source` ile çalışan betikler bu yorumlayıcıdan geçer. Tasarımı, ileride ring 3 kullanıcı alanına ve gerçek dosya sistemi/süreç altyapısına taşınabilecek şekilde ayrılmıştır (`kernel/zbash/`).

## Desteklenen dil

### Sözcükler ve tırnaklar

- Tek tırnak `'...'`: hiçbir genişletme yapılmaz.
- Çift tırnak `"..."`: `$degisken`, `${...}`, `$(...)`, `$((...))` genişletilir; `\"`, `\\`, `\$`, `` \` `` ve satır sonu `\` kaçışları işlenir.
- Ters bölü `\x`: tek karakteri kaçırır; `\` + satır sonu satır devamıdır.
- `#` yorumu yalnız sözcük başında başlar (`echo a#b` sözcüğün parçasıdır).
- Tırnaksız genişletmelerde sözcük bölme `IFS` değişkenine göre yapılır: atanmamış `IFS` için boşluk, sekme ve satır sonu geçerlidir; boş `IFS` bölmeyi kapatır; `IFS=:` gibi özel bir değer yalnız o karakterleri sınır yapar. IFS'deki boşluk karakterleri baştaki/sondaki ve ardışık boşlukları yutar; boşluk olmayan IFS sınırları ardışık geldiğinde veya değerin başında boş alan üretebilir, sondaki sınır iz bırakmaz; boşluk ile boşluk olmayan sınır komşuluğu tek sınır sayılır. Çift/tek tırnaklı ve kaçışlı genişletmeler bölünmez. Joker (`*`, `?`), dalga (`~`) ve süslü parantez genişletmesi yoktur.

### Listeler, borular ve yönlendirme

- `;` ve satır sonuyla komut dizisi; `&&` ve `||` kısa devreli listeler.
- `!` olumsuzlama; `|` boru hattı (en fazla 32 aşama).
- `{ ...; }` komut grubu (aynı kabuk durumu), `( ... )` alt kabuk (değişken/fonksiyon/konum değişiklikleri yalıtılır).
- Yönlendirme: `> dosya`/`>> dosya`, `< dosya`, `2> dosya`/`2>> dosya`, `2>&1` (o andaki stdout hedefini stderr'e kopyala), `&> dosya` (stdout ve stderr'i birlikte yönlendir), `<<< sözcük` (genişletilmiş sözcüğü sonuna yeni satır koyup stdin'e verir), `<< ETİKET` (etiket satırına kadar stdin; ayraç tırnaklıysa içerik genişletilmez). Dosya yönlendirmesi yazılabilir VFS düğümlerine (ör. `/tmp`, yazılabilir mount'lar ve `/dev/ram0`) doğrudan yazar; diğer yeni dosyalar kabuğun oturumluk RAM katmanına gider. `/dev/null` yazımı atar. VFS aygıt dosyaları `vfs_read_node()` üzerinden okunur; `/proc/uptime`, `/proc/meminfo`, `/proc/partitions`, `/dev/zero` ve 64 KiB `/dev/ram0` terminal araçlarına görünür. `cat`/`ls`/`wc`/`grep`/`head` dosya argümanları, `source`/`.` ve `test -e/-f/-r/-d` RAM+VFS ad alanını kullanır.
- Yollar kabuğun geçerli dizinine (`cwd`, başlangıçta `/`) göre çözülür; `.`, `..` ve tekrarlanan `/` sözcüksel olarak normalize edilir (ör. `cd /etc; cat ../readme.txt` → `/readme.txt`). RAM dosya ve dizin adları kanonik mutlak yoldur; bir RAM dosyası aynı adlı VFS dosyasını gölgeler, VFS dizinini ise gölgeleyemez (`echo x > /etc` hata verir). Yeni RAM dosyaları yalnız var olan bir dizinin (RAM veya VFS) altında oluşturulabilir.
- Boru aşamaları ve komut ikameleri çıktıyı konsol yakalama yığınıyla toplar; bu nedenle çekirdek komutlarının (`mem`, `uptime` vb.) `kprintf` çıktısı da boruya/redirections girebilir.
- Boru ve komut ikamesi yakalamaları 64 KiB ile sınırlıdır; sınır aşılırsa işlem bellek/yakalama hatası durumuyla başarısız olur.
- Yol adı genişletme (globbing): komut sözcüklerinde ve `for` listesinde tırnaksız `*`, `?`, `[...]`/`[!...]` desenleri RAM+VFS katmanındaki `cwd` (veya mutlak/göreli yol bileşenleri) üzerinde sıralı eşleşmelerle değiştirilir (`*.txt`, `d*/`, `/etc/vers*`, `*/*.txt`). Tırnak/kaçış glob karakterini düz tutar (`"*.txt"`, `\*`); nokta ile başlayan adlar ancak desen `.` ile başlarsa eşleşir; eşleşme yoksa sözcük tırnakları kaldırılmış haliyle kalır; sondaki `/` yalnız dizinleri eşleştirir ve korunur. Atama değerleri ve yönlendirme adlarında pathname expansion yapılmaz.

### Değişkenler ve genişletmeler

- Atama: `x=deger`, `x=$((1+2))`; birden çok atama `a=1 b=2`.
- Komut öncesi geçici atama: `x=9 komut` yalnız o komut boyunca etkilidir.
- `$x`, `${x}`, `${#x}`, `${x:-varsayilan}`, `${x-varsayilan}`, `${x:=ata}`, `${x=ata}`, `${x:+alternatif}`, `${x+alternatif}`, `${x:?mesaj}`, `${x?mesaj}`.
- Dilimleme: `${x:konum}`, `${x:konum:uzunluk}`; konum/uzunluk aritmetik ifadedir, negatif konum ve uzunluk desteklenir (`"${v: -4}"` gibi, iki nokta sonrası boşluk negatif konumu varsayılan değer operatöründen ayırır).
- Önek/sonek silme: `${x#desen}`, `${x##desen}`, `${x%desen}`, `${x%%desen}` (Bash desen sözdizimi: `*`, `?`, `[a-z]`, `[!...]`, `\` kaçış).
- Değiştirme: `${x/desen/yeni}`, `${x//desen/yeni}` (tümü), `${x/#desen/yeni}` (baş), `${x/%desen/yeni}` (son); değiştirmede `&` eşleşen metinle değişir.
- Büyük/küçük harf: `${x^}`, `${x^^}`, `${x,}`, `${x,,}` ve isteğe bağlı desen (`${x^^[a-f]}`); ASCII C locale kuralları.
- Dolaylı genişletme: `${!ad}` — `ad` değişkeninin değerini değişken adı olarak okur.
- Desenlerde tırnaklı/kaçışlı glob karakterleri düz karakterdir (`case "$x" in "$p")`, `\*`); tırnaksız genişletmeden gelen glob karakterleri etkindir. Desen işlenenleri sözcük bölmeye uğramaz.
- Özel parametreler: `$?`, `$#`, `$0`–`$9`, `${10}` gibi çok haneli konumlar, `$@`, `$*`. Tam `"$@"` her parametreyi ayrı alan olarak korur.
- Aritmetik: `$(( ifade ))` ve aritmetik komut `(( ifade ))` (sonuç sıfır değilse çıkış durumu 0, sıfırsa 1). Onluk/onaltılık (`0x..`) sayılar, değişkenler, `$x`/`$1` başvuruları, tekli `+ - ! ~`, `++`/`--` (önek/sonek), `**`, `* / %`, `+ -`, `<< >>`, `< <= > >=`, `== !=`, `& ^ |`, `&& ||`, `?:`, virgül, atama ve bileşik atamalar (`= += -= *= /= %= <<= >>= &= ^= |=`), parantezler. Atama sol tarafı düz değişken adıdır; iç içe `$(( ))` yoktur.
- Komut ikamesi: `$( komut )`, iç içe desteklenir; sondaki satır sonları kırpılır, alt kabukta çalışır. Sözdizimi hatası ikame çıktısına karışmaz (hata konsola yazılır, ikame boş döner, durum 2 olur).
- Aritmetik veya komut ikamesi içeren atama komutlarının çıkış durumu, son ikamenin durumudur (`x=$(false); echo $?` → 1).

### Bileşik komutlar ve fonksiyonlar

- `if koşul; then ...; elif koşul; then ...; else ...; fi`
- `for ad [in sözcükler...]; do ...; done` (`in` yoksa konum parametrelerini gezer)
- C tarzı döngü: `for ((başlatma; koşul; adım)); do ...; done` (boş koşul doğru kabul edilir; `continue` adımı çalıştırır)
- `while koşul; do ...; done`, `until koşul; do ...; done`; koşul olarak `(( ifade ))` kullanılabilir
- `case sözcük in [ ( ] desen [ | desen ]... ) ... ;; ... esac` — desenlerde glob (`*`, `?`, `[...]`, `\` kaçış) desteği; `;;` ve son öğede `;;` isteğe bağlı; gövde boş bırakılabilir. `;&` / `;;&` düşme biçimleri yoktur.
- Fonksiyonlar: `ad() { ...; }`, `ad() ( ... )`, `function ad { ...; }`, `function ad() { ...; }`. Gövde kaynak metin olarak saklanır ve çağrıda yeniden ayrıştırılır; `$1`.. ve `$#` çağrı argümanlarıdır. Özyineleme sınırı 64'tür.
- Akış denetimi: `break [n]`, `continue [n]`, `return [n]`, `exit [n]`. `exit` çekirdeği kapatmaz; en üst düzeyde etkileşimli kabukta istemi geri döndürür. `return` fonksiyon veya `source` betiğinden çıkar.

### Yerleşikler (builtins)

- `:`, `true`, `false`
- `echo [-n] [-e] [-E]` — `\n \t \r \a \b \e \f \v \\ \0NNN \xHH \c` kaçışları
- `printf biçim [arg...]` — `%s %c %d %i %u %o %x %X %b %%`, `- + boşluk 0` bayrakları ve genişlik; biçim argümanlar bitince yinelenir. Hassasiyet/uzunluk belirteçleri dikkate alınmaz.
- `test` / `[` — dize karşılaştırma `= == !=`, sayısal `-eq -ne -lt -le -gt -ge`, tekli `-z -n -e -f -r -d`, mantık `! -a -o` ve parantezler (parantezleri kabuk için tırnaklayın/kaçırın: `\( ... \)`); `-e/-f/-r/-d` RAM ve VFS yollarına bakar.
- `set` (argümansız değişken listesi, `set -- ...` konum parametreleri), `unset [-v] ad...`, `export ad=deger...` (yalnız kabuk içi değişken; süreç ortamı yok), `local ad[=deger]...`
- `set -o pipefail` boru hattını son sıfır olmayan aşamanın durumuyla sonuçlandırır; `set +o pipefail` varsayılan son aşama durumunu kullanır. `$?` son komutun veya boru hattının durumunu verir.
- `set -e`/`set +e` (`set -o errexit`), `set -u`/`set +u` (`set -o nounset`), birleşik `set -eu` / `set -euo pipefail` ve `set -o` seçenek listesi (`errexit`, `nounset`, `pipefail`; her biri `on`/`off`). `set -e`, sıfır olmayan bir sonuçta geçerli girdinin kalanını durdurur (`exit` akışı); `if`/`while`/`until` koşulları, `&&`/`||` sol tarafı, `!` ile olumsuzlanan boru hattı, `{ ...; }` grubunun son `&&`/`||` sonucu ve komut ikamesi (`$(...)` içinde `errexit` kapalı başlar) muaf kalır; alt kabuk `( ... )`, fonksiyon çağrısı, `(( ))` sıfır sonucu ve sıfır olmayan ikame durumlu atama tetikler. Koşul/`&&`/`||` bağlamındaki bastırma fonksiyon gövdesine de yayılır. Etkileşimli kabukta hata sonrası sonraki istem satırı çalışmaya devam eder.
- `set -u`: tanımsız değişken veya konum parametresi genişletmesi `zbash: ad: unbound variable` hatası verir ve geçerli girdiyi durdurur; `$@` ve `$*` boş konum listesinde hata vermez; `${x:-varsayilan}`, `${x-varsayilan}`, `${x:+...}` ve `${x?}` gibi operatörlü genişletmeler ile tanımlı ama boş değişkenler hata vermez. Aritmetikte tanımsız değişken okumak (düz `=` ataması dışında) aynı hatayı verir.
- `read [-r] [-p istem] [ad...]` — boru/yönlendirme girdisinden okur; girdi yoksa etkileşimli kabukta klavye/seriden satır okur (`-p` istemi yazar; backspace düzenler, Ctrl+C iptal eder, Ctrl+D boş satırda hata döndürür). Alan ayırma `IFS`'ye göre yapılır (atanmamışsa boşluk/sekme/satır sonu; boş `IFS` bölmez; `IFS=:` noktalama sınırı kullanır). Son ad kalan metni alır (baştaki/sondaki IFS boşluk karakterleri kırpılır); ad yoksa `REPLY` ham satırı alır.
- `cd [-L|-P] [dizin]` — argümansız `HOME` (başlangıçta `/`), `cd -` önceki dizine (`OLDPWD`, yeni yolu yazar). Var olan RAM veya VFS dizinlerine girer; `PWD`/`OLDPWD` güncellenir.
- `pwd` — geçerli dizini yazar (`-L`/`-P` kabul edilir).
- `ls [-l] [-a] [-1] [-F] [yol...]` — VFS dizin çocukları ile o dizin altındaki doğrudan RAM dosya/dizinlerini birleştirip sıralar; argümansız `.` dizinini listeler; birden çok argümanda dizin başlığı basar. `-l` boyut/tür, `-a` `.`/`..`, `-F` dizinlere `/` ekler. RAM dizinleri VFS ile aynı ad alanını paylaşır ve VFS girdilerini gölgeleyemez.
- `mkdir [-p] dizin...`, `rmdir dizin...`, `rm [-r|-R] [-f] dosya...`, `touch dosya...` — RAM katmanında dizin/dosya oluşturur, siler, boş dosya açar. `-p` eksik ara dizinleri yaratır (`mkdir -p a/b/c`); `rmdir` yalnız boş RAM dizinini siler; `rm -r` RAM ağacını siler; var olan adlarda `mkdir`/`touch` hata verir, VFS dizin/dosyaları salt okunur olduğundan `rm`/`rmdir`/`touch` onlara dokunamaz.
- `cp [-r|-R] kaynak... hedef` — dosyaları RAM katmanına kopyalar (kaynak RAM veya salt okunur VFS dosyası olabilir); hedef var olan bir dizinse kaynak taban adıyla içine kopyalanır. `-r`/`-R` dizinleri (VFS ağaçları dahil) özyinelemeli kopyalar, hedef dizinle birleştirir; hedef kaynağın kendisi veya altındaysa hata verir.
- `mv kaynak... hedef` — yalnız RAM dosya/dizinlerini yeniden adlandırır veya var olan bir hedef dizinin içine taşır; VFS girdileri salt okunur olduğundan taşınamaz (`Read-only file system`). Dosya hedefteki RAM dosyasını değiştirebilir, VFS dosyasının üzerine RAM örtüsü olarak yerleşebilir; dizin hedef alınmışsa hedef boş olmalıdır ve dizin kendi alt ağacına taşınamaz.
- `shift [n]`, `eval kaynak...`, `source dosya` / `. dosya` (RAM dosyasından).
- Yardımcılar: `cat [-n]`, `tee [-a]`, `wc [-l -w -c]`, `tr [-d] küme1 [küme2]` (`a-z`, `A-Z`, `0-9` aralıkları), `grep [-c -q -v -i -n] desen [dosya...]` (düz alt dize ve `^`/`$` çapaları; tam düzenli ifade değil), `head [-n N|-c N]`, `tail [-n N]` (varsayılan 10), `sort [-r -u -n]` (birleştirme sıralaması; `-n` satır başındaki sayıya göre), `uniq [-c]` (ardışık eş satırları özetler; önce `sort` kullanın), `ls`, `basename`, `dirname`, `seq [başlangıç [adım]] bitiş` (100.000 satır üst sınırı). `tee` varsayılan olarak dosyaları keser; `-a` sona ekler.

### Çekirdek komutları

Bunlar zbash yerleşiği değildir; çekirdek kabuğunun komut geri çağrısına düşer: `help`, `info`, `mem`, `memtest`, `uptime`, `clear`, `version`, `zfech`, `reboot`, `halt`. `zfech` kısa ZerOS/kernel/mimari/bellek/uptime özeti ile ASCII Z logosu gösterir; VGA logosu yeşildir. Boru/redirections içinde çıktıları yakalanabilir; girdi okumazlar.

### Etkileşimli kabuk

- Birincil istem `zerox> `, devam istemi `> `.
- Eksik tırnak, kapanmamış `if/for/while/{/(`, sonda kalan `|`, `&&`, `||`, yönlendirme hedefi veya `\` + satır sonu `ZBASH_INCOMPLETE` döndürür; kabuk sonraki satırı biriktirir.
- Satır düzenleyici: sol/sağ ok, Home/End, Delete (`ESC [ 3 ~`), Backspace; Ctrl+A (satır başı), Ctrl+E (satır sonu), Ctrl+B/F (bir karakter), Ctrl+D (imleç altındaki karakteri sil), Ctrl+U (satır başını sil), Ctrl+K (imleçten sonunu sil), Ctrl+W (önceki sözcüğü sil), Ctrl+Left/Right (sözcük atla), Ctrl+L (ekranı temizle ve satırı yeniden çiz), Ctrl+C (satırı iptal et).
- Komut geçmişi: son 16 tek satırlık komut (satır başına 192 bayt); Yukarı/Aşağı veya Ctrl+P/N; yeni satır ilk kez yukarıda geçici taslak olarak korunur; alt satırlarda gezinirken geçmiş kapalıdır; geçmiş RAM'de tutulur, diske yazılmaz.
- Sekme tamamlama: komut konumunda bilinen yerleşik/çekirdek komut adları (tekil eşleşmede sonuna boşluk), diğer konumlarda `cwd`'ye göre VFS + RAM dosya/dizin adları (tekil eşleşmede dosyaya boşluk, dizine `/`; çoklu eşleşmede ortak önek genişletilir, adaylar listelenir).
- Girdi tamponu 4096 bayttır. Devam satırlarında geçmiş/sözcük atlama yerine yalnız geçerli fiziksel satır düzenlenir; çok satırlı komutlar geçmişe tek kayıt olarak girmez.
- `clear` komutu VGA'yı siler ve seri/terminal için ANSI `ESC [ 2 J ESC [ H` gönderir; Ctrl+L aynı temizliği etkin satırı koruyarak yapar.

## Desteklenmeyenler / sınırlar

- Harici ikili/program çalıştırma, süreç, fork/exec, iş kontrolü, arka plan `&`, sinyal/tuzak (`trap`) yok.
- VFS dosya yazımı yönlendirme, `tee` ve `cp` ile paylaşılır. `mkdir`/`rmdir`/`rm`/`touch`/`mv` ve `cp -r` dizin değişiklikleri hâlâ kabuğun oturumluk RAM katmanında kalır; VFS silme/yeniden adlandırma ve genel fd kopyalama (`2>&N`, `N>&M`) yoktur. RAM dosya ve dizinleri çekirdek yeniden başlayınca kaybolur; sembolik/sert bağlantı, izin ve zaman damgası korunumu yoktur.
- `select`, diziler, `[[ ]]`, takma ad (`alias`), `declare/typeset`, süslü parantez genişletme (`{a,b}`), tilde genişletme (`~`), genişletilmiş glob (`?(...)`, `@(...)`, `**`), `nullglob`/`failglob`/`dotglob` seçenekleri, alt dize/değiştirme dışındaki ileri parametre genişletmeleri (`${x@Q}` vb.) yok. `set -x`/`-v`/`-f`/`-a` ve `shopt`/`inherit_errexit` gibi seçenekler yoktur; `set` seçenekleri `errexit`, `nounset` ve `pipefail` ile sınırlıdır.
- Ters tırnak `` `...` `` yok (yerine `$(...)`).
- `stdout` ve `stderr` için ayrı konsol hedefleri vardır; `2>&1` stderr hedefini o andaki stdout hedefine kopyalar. Boru yakalaması stdout'u toplar; stderr ayrıca yönlendirilmedikçe terminale gider.
- Komut ikamesi ve boru aşamaları gerçek süreç değil, derin kopyalanmış kabuk durumuyla yalıtılır; yakalama tamponları ve tüm aygıt girdileri için henüz genel üst sınır yok (64 KiB RAM disk girdisi desteklenir).
- `read` yalnız tek baytlık geri silme destekler; etkileşimli `read` geçmiş/sekme tamamlama sunmaz, en fazla 255 bayt okur.
- Çekirdek kabuğu tek görevlidir; komutlar çalışırken Ctrl+C kesmesi işlenmez (etkileşimli `read` sırasında Ctrl+C okumayı iptal eder).

## Modül yapısı

```
kernel/include/zerox/zbash.h   genel API (create/destroy/eval/status/callback)
kernel/zbash/zb_internal.h     arena, tampon, alan listesi, durum, AST, prototipler
kernel/zbash/zb_util.c         arena, zb_buf, zb_fields, değişken/fonksiyon/RAM dosya/dizin,
                               cp/mv, cwd'ye göre yol çözümleme, konum parametreleri, konsol yakalama
kernel/zbash/zb_pat.c          Bash desen eşleme (* ? [...] \), case ve ${x#...} için
kernel/zbash/zb_parse.c        sözcüksel çözümleyici + özyinelemeli iniş ayrıştırıcı
kernel/zbash/zb_expand.c       tırnak/genişletme, aritmetik, komut ikamesi, sözcük bölme
kernel/zbash/zb_exec.c         AST yürütme, borular, alt kabuklar, fonksiyon çağrısı
kernel/zbash/zb_builtins.c     dil yerleşikleri (echo, printf, test, read, cd, pwd, mkdir, rm, cp, mv, ...)
kernel/zbash/zb_utilcmds.c     yardımcılar (cat, tee, ls, wc, tr, grep, head, tail, sort, uniq) + tamamlama
kernel/shell.c                 satır düzenleyici, geçmiş, sekme tamamlama, çekirdek komutları
kernel/arch/x86_64/keyboard.c  PS/2 scancode → ASCII/ANSI/Ctrl çevirisi
```

Ayrıca `zb_util.c` RAM dosya/dizinlerini VFS üzerine bir önbellek/katman olarak sunar: yazma ve `mkdir`/`rm`/`touch` RAM katmanına gider, okuma önce RAM'e, yoksa salt okunur Zerofs/disk VFS'ine bakar; VFS dizinleri ve dosyaları RAM tarafından gölgelenemez/silinemez; `cp` VFS dosya/ağaçlarını RAM'e kopyalayabilir, `mv` yalnız RAM girdilerini taşır.

Ayrıştırma ağacı ve sözcükler çağrı başına arena'da tutulur ve iş bitince tek seferde bırakılır. Kalıcı durum `struct zbash` içindedir: değişkenler, fonksiyonlar, RAM dosya ve dizinleri, konum parametreleri ve akış durumu. İleride kullanıcı alanına taşınırken yalnızca konsol yakalama, RAM dosya ve çekirdek komut geri çağrısı katmanlarının sistem çağrılarıyla değiştirilmesi hedeflenir.

## Test

`./scripts/test-bash.sh` QEMU seri hattında dil/aritmetik, VFS ve RAM dosya/dizinleri, komut araçları, etkileşimli düzenleme/geçmiş/tamamlama, `set -e`/`-u`, `IFS` kelime bölme, `read` davranışı ve `read` IFS ayırmasını kontrol eder. `tee` ile dosya ve boru çıktısı, `/proc` bilgi düğümleri ve `/dev/ram0` 64 KiB okuması da kapsamdadır. `make test` betiği seri ve PS/2 klavye testlerinden sonra çalıştırır; PS/2 testi ok tuşları/geri silme/geçmiş ile klavye sürücüsünü kapsar.
