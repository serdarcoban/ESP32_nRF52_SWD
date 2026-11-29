# StickS3 sayaç programlayıcı

Sahada, M5Stack **StickS3** ile sayaç cihazlarının rapor aralığını **1 saatten 8 saate** çevirir.
Bilgisayar, internet ve sunucu gerekmez. Cihazın kendi ayar sayfasını (flash `0x2D000`) okur,
yalnızca `report_interval` alanını (ve boşsa `history_interval = 3600`) değiştirir, sayfanın geri
kalanına dokunmaz.

Eski `ESP32_nRF52_SWD` aracından (Aaron Christophel, GPL-3.0) SWD sürücüsü uyarlanmıştır. Lisans GPL-3.0.

## Akış

1. Cihaza bağlan (3 kablo), **A (KEY1)** ile oku.
2. Ekranda EUI, cihazdaki firmware sürümü (`FW 1.0.0`) ve mevcut rapor aralığı görünür. EUI cihazın etiketiyle aynı olmalı.
3. **B**: menüde sonraki seçenek, **A**: seç. Seçenekler (yazma sürümünde):
   * `8 saat yaz`: yalnızca ayar sayfasındaki `report_interval`.
   * `YENI v4 + 8 saat`: firmware v4'ü (imaj 1.4.0) yazar, sonra 8 saati yazar. Ayar sayfasına (EUI, AppKey) dokunmaz.
   * `ESKI v3 surum`: bilinen çalışan firmware'e (Daniel dist_9, imaj başlığında 1.0.0, payload v3) geri döner.
   * `SAYAC SIFIRLA` (yalnızca cihazda v4 varsa): darbe sayacını sıfırlar. Araç cihazın `GPREGRET` yazmacına istek yazar,
     v4 açılışta bunu görüp sayacı sıfırlar (pil takarken SW3'e basmakla aynı etki) ve isteği siler; araç bunu geri okuyarak doğrular.
   * Test sürümünde ek olarak `TEST gozcu` ve `TEST watchdog` (yalnızca yedek cihazlar!).
4. Onay ekranında **A**: evet, **B**: iptal.
5. Yazma + geri okuma doğrulaması başarılıysa "TAMAM" yazar, cihaz yeni firmware ile yeniden başlar. Cihazı çıkarın.

Firmware yazarken: önce 0x0–0x2D000 arası (bootloader, uygulama, reboot log) ve ayar sayfası ESP'nin flash'ına **yedeklenir**
(`/bak/<EUI>_fw.bin`, yalnızca boş olmayan 4 KB'lik sayfalar, CRC ile doğrulanır). Yedek alınamazsa cihaza dokunulmaz.
Sonra 0x0–0x2D000 silinir (**ayar sayfası 0x2D000 ve sonrası silinmez**), bootloader 0x0'a, uygulama 0x8000'e yazılır,
tüm alan geri okunup doğrulanır. Başarısızsa 3 kez denenir, olmazsa yedekten eski içerik geri yazılır ve doğrulanır.
Gömülü imajlar `images/` klasöründedir (`tools/gen_images.py` ile `src/images_data.cpp` üretilir).

Güvenlik kontrolleri (ayar): EUI `70B3D5158FFF…` ile başlamalı, AppKey boş olmamalı, `history` 3600 veya boş,
`report` 1, 8 veya boş olmalı (başka değerde yazmaz). Çip nRF52832 ya da nRF52810 olmalı (imaj ona göre seçilir).
Her başarılı işlem `/log.csv` dosyasına eklenir.

## Bağlantı (3 tel, VCC YOK)

StickS3 üst başlık (2×8, dişi). Pin numaraları M5Stack belgesine göre:

| StickS3 başlık | Sinyal | Cihaz J1 |
|---|---|---|
| pin 1 | GND | pin 6 (GND) |
| pin 2 | G5 → SWCLK | pin 8 (SWCLK) |
| pin 4 | G4 → SWDIO | pin 7 (SWDIO) |

Bağlamadığınız şeyler: cihaz VCC'si (J1 pin 5), StickS3'ün 5V/EXT_5V/3V3 pinleri. Cihaz kendi pilinden çalışır.

**J1 pin sırası multimetreyle doğrulanmadan bağlamayın:** pil yuvasının − ucu ile sürekli bip veren J1 pini GND'dir
(6. pin olmalı), + ucuyla bip veren VCC'dir (5. pin), GND'nin VCC'ye göre öbür tarafındaki iki pin sırayla SWDIO ve SWCLK.

## Derleme

Üç sürüm (`platformio.ini`): `sticks3_readonly` (yalnızca okur), `sticks3_write` (**saha**), `sticks3_test` (yedek cihazlar, test firmware'leri de menüde).
GitHub Actions her push'ta üçünü de derler ve `sticks3-programmer` adlı çıktıya koyar:
`*.merged.bin` dosyaları tarayıcıdan **0x0 adresine** yüklenir (https://espressif.github.io/esptool-js/ , Chrome ile: Connect, dosyayı 0x0 adresiyle seç, Program).
PlatformIO ile de yüklenebilir: `pio run -d sticks3_programmer -e sticks3_write -t upload`.
İlk denemede `sticks3_readonly` ile ham 40 baytı seri monitörde (115200) görürsünüz.

## Neler test edildi, neler edilmedi

Test edildi (bilgisayarda, `test/host_test.cpp`, 1676 kontrol; `test/fw_test.cpp`, 130 kontrol: tam firmware yazma, geri alma, hata enjeksiyonu):
- `yukle` klasöründeki 214 gerçek ayar dosyasının hepsi doğru sınıflanıyor (205 güncellenecek, 9 zaten 8 saat).
- Tüm akış sahte bir flash üzerinde: yedek, silme, yazma, geri okuma, EUI/AppKey değişmemesi, sayfa geri kalanının korunması.
- Hata durumları: yedek başarısız, bozuk yazma (yeniden deneme), geri yükleme, kritik hata, silme hatası, tutarsız okuma.

Henüz test EDİLMEDİ (donanım gerekir):
- Gerçek SWD haberleşmesi ve gerçek nRF52 flash'ı, yazma süresi ve NVMC davranışı.
- StickS3 tuşları (`M5.BtnA/BtnB` = KEY1/KEY2 eşlemesi) ve kart tanımı.
- Derleme gerçek PlatformIO + M5Unified ile GitHub Actions'ta başarılı; ama **cihazda çalıştırılmadı** (ekran, tuşlar, StickS3 kart tanıma).
- Firmware yazma süresi gerçek SWD hızında ölçülmedi (tahmin: 1-2 dk).

Bilinen risk: yazma sırasında kablo çekilirse cihazın çekirdeği durmuş kalabilir; pili bir kez çıkarıp takın.
Başarısız yazmada ayar sayfası boş kalabilirse yedek `/bak/` içindedir.

## Dosyalar

- `src/config_page.h`: ayar sayfası düzeni, doğrulama, yeni sayfa üretimi (donanımsız).
- `src/workflow.h`: okuma → yedek → silme → yazma → geri okuma akışı (donanımsız).
- `src/swd.*`, `src/nrf_target.*`: SWD ve nRF52 flash erişimi.
- `src/main.cpp`: ekran ve tuşlar.
- `test/host_test.cpp`: bilgisayarda test (`g++ -std=c++17 -Isrc test/host_test.cpp -o t && ./t <yukle_klasoru>`).
