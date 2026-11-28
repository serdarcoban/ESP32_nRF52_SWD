# StickS3 sayaç programlayıcı

Sahada, M5Stack **StickS3** ile sayaç cihazlarının rapor aralığını **1 saatten 8 saate** çevirir.
Bilgisayar, internet ve sunucu gerekmez. Cihazın kendi ayar sayfasını (flash `0x2D000`) okur,
yalnızca `report_interval` alanını (ve boşsa `history_interval = 3600`) değiştirir, sayfanın geri
kalanına dokunmaz.

Eski `ESP32_nRF52_SWD` aracından (Aaron Christophel, GPL-3.0) SWD sürücüsü uyarlanmıştır. Lisans GPL-3.0.

## Akış

1. Cihaza bağlan (3 kablo), **A (KEY1)** ile oku.
2. Ekranda EUI ve mevcut değer görünür. EUI cihazın etiketiyle aynı olmalı.
3. (Yazma açıkken) **A**: 8 saate yaz, **B**: iptal.
4. Yazma + geri okuma doğrulaması başarılıysa "TAMAM" yazar, cihaz yeniden başlar. Cihazı çıkarın.

Güvenlik kontrolleri: EUI `70B3D5158FFF…` ile başlamalı, AppKey boş olmamalı, `history` 3600 veya boş,
`report` 1, 8 veya boş olmalı (başka değerde yazmaz). Yazmadan önce eski sayfanın kopyası ESP'nin kendi
flash'ına (`/bak/<EUI>.bin`) kaydedilir; kayıt başarısızsa cihaza dokunulmaz. Yazma başarısızsa üç kez
denenir, olmazsa eski ayar geri yazılır. Her başarılı işlem `/log.csv` dosyasına eklenir.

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

PlatformIO (VS Code eklentisi) ile `sticks3_programmer` klasörünü açın ve yükleyin.
`platformio.ini` içinde `-DWRITE_ENABLED=0` varsayılandır: **yalnızca okur**.
İlk denemede ham 40 baytı seri monitörde (115200) görürsünüz. Doğru çıkarsa `-DWRITE_ENABLED=1` yapıp yeniden yükleyin.

## Neler test edildi, neler edilmedi

Test edildi (bilgisayarda, `test/host_test.cpp`, 1676 kontrol):
- `yukle` klasöründeki 214 gerçek ayar dosyasının hepsi doğru sınıflanıyor (205 güncellenecek, 9 zaten 8 saat).
- Tüm akış sahte bir flash üzerinde: yedek, silme, yazma, geri okuma, EUI/AppKey değişmemesi, sayfa geri kalanının korunması.
- Hata durumları: yedek başarısız, bozuk yazma (yeniden deneme), geri yükleme, kritik hata, silme hatası, tutarsız okuma.

Henüz test EDİLMEDİ (donanım gerekir):
- Gerçek SWD haberleşmesi ve gerçek nRF52 flash'ı, yazma süresi ve NVMC davranışı.
- StickS3 tuşları (`M5.BtnA/BtnB` = KEY1/KEY2 eşlemesi) ve kart tanımı.
- Derleme: kodun sözdizimi sahte başlıklarla denendi, gerçek M5Unified/Arduino-ESP32 ile derlenmedi.

Bilinen risk: yazma sırasında kablo çekilirse cihazın çekirdeği durmuş kalabilir; pili bir kez çıkarıp takın.
Başarısız yazmada ayar sayfası boş kalabilirse yedek `/bak/` içindedir.

## Dosyalar

- `src/config_page.h`: ayar sayfası düzeni, doğrulama, yeni sayfa üretimi (donanımsız).
- `src/workflow.h`: okuma → yedek → silme → yazma → geri okuma akışı (donanımsız).
- `src/swd.*`, `src/nrf_target.*`: SWD ve nRF52 flash erişimi.
- `src/main.cpp`: ekran ve tuşlar.
- `test/host_test.cpp`: bilgisayarda test (`g++ -std=c++17 -Isrc test/host_test.cpp -o t && ./t <yukle_klasoru>`).
