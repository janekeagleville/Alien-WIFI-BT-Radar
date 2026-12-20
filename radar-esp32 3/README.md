# Radar obcych telefonów — Waveshare ESP32-S3-Touch-AMOLED-1.75C

Płytka pasywnie nasłuchuje Wi-Fi i Bluetooth LE i rysuje okrągły radar.
Najpierw uczy się otoczenia: domowych telefonów, routerów i sprzętu sąsiadów.
Potem czuwa. Gdy pojawi się nowe urządzenie, które wygląda na telefon, płytka:

- wyświetla napis **ALIEN** i świecącą sylwetkę człowieka, która jest tym większa i tym bliżej środka, im silniejszy sygnał,
- piszczy coraz wyżej i coraz częściej (od ok. 1,4 s do 0,15 s między sygnałami),
- podaje zgrubną odległość i typ sygnału (np. „~3 m | BLE Apple”).

Płytka niczego nie nadaje: tylko słucha.

Napisy na ekranie są po angielsku: SCANNING (czuwanie), LEARNING (nauka),
ALIEN (obcy), known / alien / on air (znane / obce / w eterze).

## Wgranie

```bash
cd radar-esp32
pio run -t erase && pio run -t upload
```

`erase` czyści flash z poprzedniego firmware'u (np. Desktop Buddy).
Logi znajdziesz po wpisaniu `pio device monitor`.

## Obsługa (dotyk)

| Gest | Działanie |
|---|---|
| stuknięcie w dolną część ekranu | czułość: FAR (−85 dBm) → MEDIUM (−75) → NEAR (−65) |
| stuknięcie w resztę ekranu podczas alarmu | wyciszenie na 2 minuty |
| przytrzymanie 2 s | nauka przez 2 min: dopisuje do znanych wszystko, co jest teraz w pobliżu (np. po wizycie gościa, którego chcesz „oswoić”) |
| przytrzymanie 8 s | wyczyszczenie bazy i nauka od zera (5 min) |
| przytrzymanie 15 s | wyłączenie płytki (baza zostaje zapisana) |

Wyłączoną płytkę włączasz krótkim naciśnięciem przycisku **PWR**. Obsługuje to
sam układ zasilania AXP2101, więc działa niezależnie od programu. Pasek dookoła
tarczy pokazuje, ile jeszcze trzymać, a napis mówi, co się stanie po puszczeniu.

Przy pierwszym uruchomieniu (pusta baza) nauka trwa 5 minut i włącza się sama.
**Podczas nauki wszystkie telefony domowników powinny być w domu i włączone.**

Baza siedzi w pamięci NVS i przetrwa wyłączenie zasilania.

## Jak to działa i czego się po tym spodziewać

Co płytka słyszy:
- **beacony Wi-Fi**, czyli routery i hotspoty w telefonach (adres BSSID jest stały),
- **probe requesty Wi-Fi**: telefon szuka znanych sieci,
- **ramki danych Wi-Fi**: telefon połączony z jakąś siecią (w obrębie jednej sieci adres jest stały),
- **reklamy BLE**: iPhone'y nadają je prawie bez przerwy, Android rzadziej. Producenta rozpoznaje się po identyfikatorze firmy (Apple, Samsung, Google, Microsoft).

Najważniejsze ograniczenie to **losowe adresy MAC**. Współczesne telefony (iOS, Android)
co kilkanaście minut zmieniają adres BLE i adres, którym szukają sieci Wi-Fi.
Takiego telefonu nie da się rozpoznać po adresie, więc radar działa dwutorowo:

1. **Urządzenia o stałym adresie** (routery, połączeni klienci Wi-Fi, starszy sprzęt)
   zapamiętuje po adresie. Nowe urządzenie powyżej progu daje alarm.
2. **Urządzenia z losowym adresem** zlicza. Podczas nauki zapamiętuje, ile takich
   telefonów i akcesoriów jest zwykle w zasięgu (osobno dla każdej czułości).
   Gdy jest ich więcej niż zwykle przez kilka sekund, uznaje najnowsze za obce.

Z tego wynikają konsekwencje:
- Alarm może się włączyć, gdy domownik przyniesie dodatkowe urządzenie
  (np. słuchawki albo zegarek) albo gdy obok przejdzie ktoś z telefonem.
  Wtedy przytrzymaj ekran 2 s, żeby dopisać obecne urządzenia.
- Telefon wyłączony, w trybie samolotowym albo z wyłączonym Wi-Fi i Bluetoothem jest niewidoczny.
- **Odległość jest bardzo zgrubna**: ściany, ciało i kieszeń tłumią sygnał.
  Traktuj ją jako „blisko / dalej”, nie jako pomiar.
- **Kąt na radarze nie oznacza kierunku.** Pojedyncza antena nie zna kierunku.
  Każde urządzenie ma stały, przypadkowy kąt, żeby punkty się nie nakładały.
  Od środka radaru dzieli je tylko siła sygnału.

Ustawienia (progi, czasy nauki, okna widoczności) są na górze `src/main.cpp`.

## Pochodzenie kodu

Warstwa sprzętowa (`src/hw/`, `lib/ES8311`, plik płytki) pochodzi z
[claude-desktop-buddy-esp32](https://github.com/vthinkxie/claude-desktop-buddy-esp32)
(licencja MIT, patrz `LICENSE-buddy-hw`). Jedyna zmiana: obraz ma pełną
rozdzielczość 466×466 zamiast skalowanego płótna 184×224.

Prywatność: urządzenie nie wysyła nic do sieci i nie zapisuje historii.
W pamięci trzyma tylko listę adresów urządzeń uznanych za znane.
