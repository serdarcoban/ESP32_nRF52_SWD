# StickS3 sayaç programlayıcı

Sahada, M5Stack **StickS3** ile sayaç cihazlarının rapor aralığını **1 saatten 8 saate** çevirir.
Bilgisayar, internet ve sunucu gerekmez. Cihazın kendi ayar sayfasını (flash `0x2D000`) okur,
yalnızca `report_interval` alanını (ve boşsa `history_interval = 3600`) değiştirir, sayfanın geri
kalanına dokunmaz.

Eski `ESP32_nRF52_SWD` aracından (Aaron Christophel, GPL-3.0) SWD sürücüsü uyarlanmıştır. Lisans GPL-3.0.

## Akış (ekranlar `src/screens.h` içinde, 20 sütun × 8 satır)

1. Cihaza bağlan (3 kablo, cihazın pili takılı), **A (KEY1)** ile oku. Bağlantı 3 kez otomatik denenir.
2. Okuma sonrası ekran: EUI, `FW 1.0.0 v3 rapor:1`, sarı `SECENEKLER:` başlığı ve seçenekler. **B**: imleç (`>`, yeşil) sonraki seçeneğe, **A**: seç.
   * `v4 yukle`: firmware v4'ü (imaj 1.4.0) yazar; rapor aralığı 8 saat değilse onu da 8 saate çeker. Cihaz zaten v4 ise bu seçenek görünmez.
   * `8 saat yaz`: yalnızca v4 çalıştıran ama rapor aralığı 8 olmayan cihazda görünür (v4 yazıldıktan sonra ayar yazılamadıysa).
   * `v3'e geri don`: bilinen çalışan firmware'e (Daniel dist_9, imaj başlığında 1.0.0, payload v3) döner. Ayar sayfasına dokunmaz.
   * `Yedekler`: aşağıya bakın.
   * Test sürümünde ek olarak `8 saat yaz`, `TEST gozcu`, `TEST watchdog` (yalnızca yedek cihazlar!).
3. Onay ekranında **A**: evet, **B**: iptal.
4. Yedek, yazma ve doğrulama aşamaları yüzde çubuğuyla görünür. Başarılıysa yeşil `ISLEM TAMAM`, cihaz yeni firmware ile yeniden başlar. Kabloyu çıkar, **A** ile yeni cihaza geç.
5. Hata ekranları: `BAGLANAMADI`, `TANINMAYAN CIHAZ` (okunabilen çip ve kimlik yazılır), `AYAR SAYFASI BOS`, `BEKLENMEYEN DEGER`, `KORUMALI CIHAZ` (APPROTECT), `CIHAZ DEGISTI`, `HAFIZA DOLU`, `YEDEK ALINAMADI`, `YAZMA HATASI` (eski sürüm geri yüklendi), `AYAR YAZILAMADI`, `KRITIK HATA` (A: yedekten geri yüklemeyi tekrar dene, B: çıkış). Hata ekranlarının hiçbirinde cihaza yazılmış yarım iş bırakılmaz; kritik hata hariç hepsinde cihaz ya hiç değişmemiştir ya da eski haline geri dönmüştür.

### Yedekler

Boşta ekranında **B** ya da okuma sonrası menüden `Yedekler`: stick kendi WiFi ağını açar (`STICK-xxxx`, şifre `12345678`), telefon bağlanınca sayfa kendiliğinden açılır (açılmazsa `http://192.168.4.1`, **http**, https değil).
Sayfadaki düğme tek bir ZIP indirir: her cihazın ham yedeği (`bak/`), `ozet.txt` (EUI, AppEUI, AppKey, ayar içeriği, indirme zamanı: telefonun saati, stick ve yazılım sürümü) ve `islem_kaydi.csv` (hangi cihazda ne yapıldı, sonuç).
Stick indirmenin telefona kaydedilip kaydedilmediğini bilemez; ZIP'i açıp kontrol edin, gönderin. Sonra stick'te **A**: yedekleri sil (onay ekranı çıkar), **B**: geri.
Telefonun "bu ağda internet yok" uyarısında "bağlı kal / yine de kullan" denmeli; bazı telefonlarda otomatik açılan küçük pencere dosya indiremez, o durumda adresi Chrome/Safari'de açın.
Stick'in kendi saati (RTC) varsa işlem kaydına yazılır; yoksa kayıtta sıra numarası ve stick'in açılıştan beri geçen ms'si bulunur.

Firmware yazarken: önce 0x0–0x2D000 arası (bootloader, uygulama, reboot log) ve ayar sayfası ESP'nin flash'ına **yedeklenir**
(`/bak/<EUI>_fw.bin`, yalnızca boş olmayan 4 KB'lik sayfalar, CRC ile doğrulanır; cihazdaki sayfa bilinen v3 ile aynıysa saklanmaz, yedek ~8 KB tutar). Yedek alınamazsa cihaza dokunulmaz.
Sonra 0x0–0x2D000 silinir (**ayar sayfası 0x2D000 ve sonrası silinmez**), bootloader 0x0'a, uygulama 0x8000'e yazılır,
tüm alan geri okunup doğrulanır. Başarısızsa 3 kez denenir, olmazsa yedekten eski içerik geri yazılır ve doğrulanır.
Gömülü imajlar `images/` klasöründedir (`tools/gen_images.py` ile `src/images_data.cpp` üretilir).

Güvenlik kontrolleri (ayar): EUI `70B3D5158FFF…` ile başlamalı, AppKey boş olmamalı, `history` 3600 veya boş,
`report` 1, 8 veya boş olmalı (başka değerde yazmaz, menü açılmaz). Çip nRF52832 ya da nRF52810 olmalı (imaj ona göre seçilir).

## Bağlantı (3 tel, VCC YOK)

StickS3 üst başlık (2×8, dişi). Pin numaraları M5Stack belgesine göre:

| StickS3 başlık | Sinyal | Cihaz J1 |
|---|---|---|
| pin 1 | GND | pin 6 (GND) |
| pin 2 | G5 → SWCLK | pin 8 (SWCLK) |
| pin 4 | G4 → SWDIO | pin 7 (SWDIO) |

Bağlamadığınız şeyler: cihaz VCC'si (J1 pin 5), StickS3'ün 5V/EXT_5V/3V3 pinleri. Cihaz kendi pilinden çalışır.

### Yedek kartlar (2×4 delik bloğu, JST-SH takılı değil)

Daniel'in eski ESP32 aracıyla kullandığı yöntemle aynı delikler; dupont pini deliğe lehimsiz oturur. Delik sırası (bloğun tek bir satırı, 4 delik):

| Kart deliği | Sinyal | StickS3 başlığı |
|---|---|---|
| 1 | SWDIO | pin 4 (G4) |
| 2 | GND | pin 1 (GND) |
| 3 | SWCLK | pin 2 (G5) |
| 4 | VCC | **bağlanmaz** (kartın kendi pili takılı olmalı) |

Kaynak: eski araçta `swd_data_pin 19` → delik 1, GND → delik 2, `swd_clock_pin 21` → delik 3, 3V3 → delik 4.
Bağlamadan önce doğrulayın: delik 2 pil yuvasının − ucuyla, delik 4 + ucuyla bip vermeli. Tutmuyorsa numaralama tersten gidiyordur, bağlamayın.

**J1 pin sırası multimetreyle doğrulanmadan bağlamayın:** pil yuvasının − ucu ile sürekli bip veren J1 pini GND'dir
(6. pin olmalı), + ucuyla bip veren VCC'dir (5. pin), GND'nin VCC'ye göre öbür tarafındaki iki pin sırayla SWDIO ve SWCLK.

## Derleme

Üç sürüm (`platformio.ini`): `sticks3_readonly` (yalnızca okur), `sticks3_write` (**saha**), `sticks3_test` (yedek cihazlar, test firmware'leri de menüde).
GitHub Actions her push'ta üçünü de derler ve `sticks3-programmer` adlı çıktıya koyar:
`*.merged.bin` dosyaları tarayıcıdan **0x0 adresine** yüklenir (https://espressif.github.io/esptool-js/ , Chrome ile: Connect, dosyayı 0x0 adresiyle seç, Program).
PlatformIO ile de yüklenebilir: `pio run -d sticks3_programmer -e sticks3_write -t upload`.
İlk denemede `sticks3_readonly` ile ham 40 baytı seri monitörde (115200) görürsünüz.

## Neler test edildi, neler edilmedi

Test edildi (bilgisayarda, `test/host_test.cpp`, 1676 kontrol; `test/fw_test.cpp`, 144 kontrol: tam firmware yazma, geri alma, hata enjeksiyonu):
- `yukle` klasöründeki 214 gerçek ayar dosyasının hepsi doğru sınıflanıyor (205 güncellenecek, 9 zaten 8 saat).
- Tüm akış sahte bir flash üzerinde: yedek, silme, yazma, geri okuma, EUI/AppKey değişmemesi, sayfa geri kalanının korunması.
- Hata durumları: yedek başarısız, bozuk yazma (yeniden deneme), geri yükleme, kritik hata, silme hatası, tutarsız okuma.

Henüz test EDİLMEDİ (donanım gerekir):
- Gerçek SWD haberleşmesi ve gerçek nRF52 flash'ı, yazma süresi ve NVMC davranışı.
- StickS3 tuşları (`M5.BtnA/BtnB` = KEY1/KEY2 eşlemesi) ve kart tanımı.
- Derleme gerçek PlatformIO + M5Unified ile GitHub Actions'ta başarılı; ama **cihazda çalıştırılmadı** (ekran, tuşlar, StickS3 kart tanıma).
- Firmware yazma süresi gerçek SWD hızında ölçülmedi (tahmin: 1-2 dk).
- WiFi erişim noktası, telefonda sayfanın kendiliğinden açılması, ZIP indirme (telefonlara göre değişir), StickS3'te RTC olup olmadığı.
- Ekran satırları bilgisayarda doğrulandı (her ekran 8 satır ve 20 karakter içinde), gerçek ekranda görünümü doğrulanmadı.

Bilinen risk: yazma sırasında kablo çekilirse cihazın çekirdeği durmuş kalabilir; pili bir kez çıkarıp takın.
Başarısız yazmada ayar sayfası boş kalabilirse yedek `/bak/` içindedir.

## Dosyalar

- `src/config_page.h`: ayar sayfası düzeni, doğrulama, yeni sayfa üretimi (donanımsız).
- `src/workflow.h`: okuma → yedek → silme → yazma → geri okuma akışı (donanımsız).
- `src/swd.*`, `src/nrf_target.*`: SWD ve nRF52 flash erişimi.
- `src/main.cpp`: tuşlar, akış, WiFi/ZIP.
- `src/screens.h`: tüm ekran metinleri (bilgisayarda test edilir: 8 satır, 20 karakter).
- `src/zipstream.h`: akıtılan ZIP (sıkıştırmasız).
- `src/fw_flash.h`: firmware yazma, yedek, geri yükleme, ilerleme bildirimi.
- `test/host_test.cpp`: bilgisayarda test (`g++ -std=c++17 -Isrc test/host_test.cpp -o t && ./t <yukle_klasoru>`).
