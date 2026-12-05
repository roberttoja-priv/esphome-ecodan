# Ecodan CN105 – ESPHome (odczyt + ograniczone sterowanie + harmonogram CWU)

Własny komponent `ecodan_ro` dla pomp Mitsubishi Ecodan (powietrze-woda, FTC4–FTC7) podłączonych do złącza CN105.

## Co robi

**Odczyt (wszystko, co znany protokół udostępnia):** temperatury instalacji (zasilanie/powrót, CWU, strefy, bufor THW10, kocioł), obieg chłodniczy (TH2/3/4/6/8/32/33, skraplanie, przegrzanie, dochłodzenie), sprężarka (Hz, godziny pracy), przepływ, moc, nastawy, tryby, flagi (odszranianie, wymuszenie, zakazy, urlop, server control), pompy, zawory, grzałki, wejścia termostatów, kody błędów, zegar i firmware FTC, energia pobrana/oddana za poprzednią dobę + COP.

**Sterowanie (tylko to):**
| Encja | Ramka CN105 |
|---|---|
| Zasilanie ON/standby | `0x32`, flaga `0x01`, bajt 3 |
| Tryb grzania strefy 1 (pokojowa / zasilanie / krzywa) | `0x32`, flaga `0x08`, bajt 6 |
| Tryb CWU (normalny / eko) | `0x32`, flaga `0x04`, bajt 5 |
| Nastawa CWU | `0x32`, flaga `0x20`, bajty 8–9 (×100) |
| Wymuś grzanie CWU | `0x34`, flaga `0x01`, bajt 3 |
| Termostat „Dom” (nastawa pokojowa strefy 1) | `0x32`, flaga `0x80`, bajty 10–11 (×100) – tylko w trybie „Temperatura pokojowa” |
| Termostat „CWU” | to samo co „Nastawa CWU (w oknie)” |
| Obniżenie CWU poza oknem | `0x32`, flaga `0x20` (zmiana nastawy) |

Chłodzenie, tryb urlopowy, nastawy stref, zakazy CO itp. – **nie są** wystawione do zapisu.
`read_only: true` w YAML całkowicie wyłącza wysyłanie ramek SET.

## Harmonogram CWU

- Dwa okna czasowe, edytowalne w HA (domyślnie **05:00–07:30** i **15:00–22:00**, harmonogram włączony).
- **W oknie** nastawa CWU = „Nastawa CWU (w oknie)” (domyślnie **45 °C**).
- **Poza oknem** nastawa CWU = „Harmonogram CWU – nastawa poza oknem” (domyślnie **35 °C**).
- Blokada działa **wyłącznie przez zmianę nastawy** (ramka `0x32`, tak samo jak zmiana nastawy z pilota). Komponent nie używa zakazów CWU ani trybu *server control*.
- „Wymuś grzanie CWU” poza oknem podnosi nastawę do wartości z okna do końca wymuszenia (maks. 3 h).
- Przy aktywnym harmonogramie nastawę narzuca ESP – zmiana na pilocie zostanie nadpisana. Po wyłączeniu harmonogramu obniżona nastawa wraca do wartości z okna, a zmiany z pilota są znowu przejmowane.
- Jeśli FTC nie przyjmie nastawy (np. 35 °C poniżej minimum w FTC), po 3 próbach komponent przestaje ją wysyłać, a status pokazuje „FTC nie przyjmuje nastawy …”.
- Do pierwszej synchronizacji czasu po restarcie ESP harmonogram nic nie zmienia.

## Instalacja

1. Skopiuj `ecodan-cn105.yaml` do katalogu ESPHome (np. `/config/esphome/`). Komponent pobierany jest bezpośrednio z tego repo (`external_components: github://roberttoja-priv/esphome-ecodan@main`). Do pracy lokalnej podmień źródło na `type: local`, `path: components`.
2. W `secrets.yaml` dodaj `ecodan_api_key`, `ecodan_ota_password`, `wifi_ssid`, `wifi_password`.
3. **Ustaw piny UART i płytkę** (`substitutions` + `esp32.board`) tak jak w dotychczasowej konfiguracji gekkekoe – domyślnie jak w gekkekoe dla ESP32-S3: TX=GPIO1, RX=GPIO2 z pull-upem.
4. Pierwsze uruchomienie zrób z `read_only: true`, porównaj odczyty z menu serwisowym, potem przełącz na `false`.
5. Po dodaniu nowych encji do `sensor.py` / `binary_sensor.py` / `text_sensor.py` uruchom `python3 tools/gen_ids.py` (regeneruje `ecodan_ids.h`).

Do CN105 można podłączyć tylko jedno urządzenie – ten firmware **zastępuje** dotychczasowy (gekkekoe), wraz z jego auto-adaptive.

## Do weryfikacji po pierwszym uruchomieniu

Offsety pochodzą z dokumentacji protokołu (`protocol.md` w repo gekkekoe), a sumy kontrolne zgadzają się z referencyjnymi ramkami. Kilka pól jest w źródle opisanych niejednoznacznie – porównaj z menu serwisowym:
- **Czas pracy sprężarki** (`0x13`) – przyjęto `bajt3 + uint16(bajty 4–5) × 100`.
- **Dochłodzenie / TH3 / TH6 / TH32** (`0x0F`) – skala `÷2 − 39`; pola dostępne od FTC6, część tylko FTC7.
- **Kod błędu** – `8000` traktowany jako „brak błędu”.
- **Histereza CWU / zasilanie min/maks** (`0x09`) – skala `÷2 − 40`.
- **Energia** – `uint16 kWh + setne`; FTC podaje sumę za poprzednią dobę, aktualizowaną raz dziennie ok. północy.

Logi `VERBOSE` pokazują surowe ramki TX/RX.
