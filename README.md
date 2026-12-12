# Native OpenXR VR Mod for Trackmania² / ManiaPlanet 4

[English](#english) | [Русский](#русский)

---

## English

Native C++ OpenXR 6DoF VR mod for **Trackmania² / ManiaPlanet 4** (`Canyon`, `Stadium`, `Valley`, `Lagoon`, and custom titles/modes).  
Implemented as a standalone `d3d11.dll` proxy — **no Openplanet**, no external injectors, and no game file patching required. When no VR headset is connected, the game runs normally in flat desktop mode.

### Features

- **True 6DoF Stereo via OpenXR:** Works with Virtual Desktop (VDXR), SteamVR, and Oculus/Meta OpenXR runtimes.
- **Native VR Resolution, Smooth Desktop Mirror & CAS:** Renders at the headset's VR resolution with live scaling, smooth stabilized desktop mirror (`Stabilized` / `Single Eye` / `Raw` / `Off` + zoom), and optional **AMD CAS sharpening** (`[EXP]`).
- **In-Game VR Settings UI (`F5` / `Hold A`):** Bilingual (`EN` / `RU`) 7-tab menu (`Camera`, `Wheel & FFB`, `Race HUD`, `Display`, `[EXP]`, `Keybinds`, `Controllers`) with full keyboard & controller rebinding and a one-click **Compact (60%/80% TKL)** keybind preset.
- **3D Menus & Multi-Controller Profiles:** Articulated 3D controller models with a laser pointer in menus and editors, auto-detected + manual OpenXR profiles (**Oculus Touch**, **Pico 4 / Neo 3**, **Valve Index**, **HTC Vive**, **HP Reverb G2 / WMR**), and a conflict-free XInput driving bridge with smart input-source detection for keyboard, gamepad, and wheel users.
- **Virtual Air Steering Wheel:** Interactive 3D cockpit wheel with 1- or 2-hand Grip steering, automatic rotation matching front wheels when released, optional sticky grip, pseudo-FFB haptics, optional 8-LED RPM/Shift/Turbo bar, and Grab-to-Place positioning.
- **Modular 7-Panel Race HUD:** **Speed / RPM / Gear / Turbo / FPS**, **Timer / Laps / Respawns**, **Checkpoints / Split**, **Rank / Medals**, **4-Wheel Grip / Slip / Surface**, **3D Next-CP / Finish Compass**, and **Pop-up Split Delta Bar** — saved per 3D car model, with adjustable opacity, minimal frameless style, cockpit-only visibility, and auto-hiding of the game's standard 2D HUD while driving (auto-restored on Finish, Pause menu, Podium, `Tab` scoreboard, or outside cockpit).
- **VR Map Editor & Car Painter:** Full 6DoF camera orbit/pan/zoom/pinch, direct VR hand placement & car painting rays, switchable `Wrist` / `Desk` / `Full` VR panels, control hints card, and seamless Map Editor ↔ Test Drive transitions.
- **5 Camera Presets & Per-Car / Per-Mode Profiles:** **Cockpit LHD**, **Cockpit RHD**, **Cockpit Center**, **Hood**, and **Game Cam Default** (3rd-person); auto-saved per mode & 3D car model in `%USERPROFILE%\Documents\Maniaplanet\tm2_vr.ini` with per-car reset.
- **Car Window Glass Hiding & Stunt Car Fix:** Removes distracting windshield reflections in Cockpit and Hood views and prevents the car mesh from disappearing during stunts and flips.
- **Comfort & Sensory (`[EXP]`):** Comfort Vignette, stereo-locked G-Force head motion, Look-to-Apex, and Haptic Race Cues for countdown and checkpoint splits.

### Installation & Uninstall

1. Download `d3d11.dll` from [Releases](https://github.com/galolonca/Native-OpenXR-TM2-for-ManiaPlanet/releases).
2. Copy `d3d11.dll` into your game directory next to `ManiaPlanet.exe` (for example, `Steam\steamapps\common\ManiaPlanet_TMCanyon\`).
3. Start your OpenXR runtime (Virtual Desktop / SteamVR / Meta Link) and launch the game normally.

**Uninstall:** Simply delete `d3d11.dll` from the game directory.

### Controls

All keyboard bindings and VR controller shortcuts can be customized inside the in-game **VR Settings (`F5` / `Hold A`)** menu, including a **Compact (60%/80%)** preset (`Alt + Arrows / W / S / R`) for keyboards without a Numpad.

#### Keyboard (Default)

| Key | Action |
| :--- | :--- |
| `F5` | Open / close in-game VR Settings menu |
| `F6` | Cycle VR resolution (`1.0x` → `1.25x` → `0.85x` → Desktop) |
| `F7` | Toggle Cockpit handedness (`LHD` ↔ `RHD`) |
| `F8` | Recenter VR pose, menu, and HUD |
| `F9` | Toggle `Auto (6DoF + UI)` ↔ `Quad (Cinema)` mode |
| `F10` | Cycle camera presets (`LHD` → `RHD` → `Center` → `Hood` → `Default`) |
| `F11` | Cycle horizon lock (`0%` / `35%` / `70%` / `100%`) |
| `F12` | Toggle Race HUD anchor (`Cockpit-Fixed` ↔ `Head-Locked`) |
| `Numpad 4 / 6` | Shift camera left / right |
| `Numpad 8 / 2` | Shift camera up / down |
| `Numpad + / -` | Shift camera forward / backward |
| `Numpad 5` | Reset camera offset for current preset |

#### VR Controllers (Default)

| Context & Input | Action |
| :--- | :--- |
| **Anytime:** `Hold A` (`0.35s`, `Tap = A`) | Open / close VR Settings menu (customizable in **Controllers**) |
| **Menu:** Laser pointer + Trigger | Point and click menu elements |
| **Driving:** Left Stick or `Grip` Air Wheel | Steer (Thumbstick or 1/2-hand 3D cockpit wheel) |
| **Driving:** `R-Trig` / `L-Trig` & `R-Stick` | Accelerate / Brake & D-Pad |
| **Driving:** `L3` / `Y` / `R3` | Recenter / `LHD` ↔ `RHD` / Cycle preset (customizable) |
| **Map Editor:** `L/R-Stick`, `1 Grip`, `2 Grips` | Move / Orbit, Drag World, Pinch Zoom (`R3` cycles UI mode) |
| **Map Editor:** `R-Trig` / `L-Trig`, `A/B`, `X/Y` | Place / Delete, Rotate / RMB, Undo / Redo |
| **Car Painter:** `R-Trig` / `L-Trig`, `A/B`, `X/Y` | Spray / Roll `+90°`, Symmetry / Picker, Undo / Redo (`1/2 Grips` Orbit/Zoom) |

### Requirements & Compatibility

- Tested on Steam **ManiaPlanet 4 (`x64`, `2019.11.19.1850`)** with Virtual Desktop (OpenXR).
- Requires an active 64-bit OpenXR runtime.

### Building from Source

- **Requirements:** Windows x64, Visual Studio 2022 (Desktop development with C++, `ml64`, Windows SDK).
- Run `build.bat` from the repository root; the compiled proxy is written to `bin\d3d11.dll`.

### Authors & License

- **Authors:** [galolonca](https://github.com/galolonca) & Antigravity (Google DeepMind)
- Released under the [MIT License](LICENSE).
- Uses [MinHook](https://github.com/TsudaKageyu/minhook) (BSD-2-Clause) and Khronos [OpenXR SDK headers](https://github.com/KhronosGroup/OpenXR-SDK) (Apache-2.0).
- Embedded 3D controller geometry (`src/vr_controller_mesh_data.h`) is derived from Unity XR Interaction Toolkit Starter Assets (`UniversalController.fbx`) under the Unity Companion License.

---

## Русский

Нативный C++ OpenXR 6DoF VR-мод для **Trackmania² / ManiaPlanet 4** (`Canyon`, `Stadium`, `Valley`, `Lagoon` и кастомные тайтлы/режимы).  
Полностью нативный `d3d11.dll`-прокси: **без Openplanet**, без сторонних инъекторов и без патчинга файлов игры. Если VR-шлем не подключён, игра запускается в обычном плоском режиме.

### Основные возможности

- **Настоящее 6DoF-стерео через OpenXR:** работает с Virtual Desktop (VDXR), SteamVR и Oculus/Meta OpenXR.
- **Нативное VR-разрешение, плавное зеркало монитора и CAS:** рендер в разрешении шлема со сменой масштаба на лету, сглаженное зеркало рабочего стола (`Stabilized` / `Single Eye` / `Raw` / `Off` + зум) и опциональная резкость **AMD CAS** (`[EXP]`).
- **Внутриигровое меню настроек VR (`F5` / `Удерж. A`):** интерфейс на русском и английском с 7 вкладками (`Камера`, `Руль и FFB`, `HUD гонки`, `Экран`, `[EXP]`, `Клавиши`, `Контроллеры`), полным переназначением клавиш и пресетом **Компакт (60%/80% TKL)** без Numpad.
- **3D-меню и профили контроллеров:** анимированные 3D-модели контроллеров с лазером в меню и редакторах, автоопределение + ручной выбор профилей OpenXR (**Oculus Touch**, **Pico 4 / Neo 3**, **Valve Index**, **HTC Vive**, **HP Reverb G2 / WMR**) и XInput-мост вождения, не конфликтующий с клавиатурой, геймпадом и рулём.
- **Виртуальный воздушный руль:** интерактивный 3D-руль в салоне с хватом одной или двумя руками, синхронным вращением за передними колёсами когда руль отпущен, опциональным прилипающим хватом, pseudo-FFB виброотдачей, 8-сегментной LED-полоской RPM/Turbo и ручным размещением в кокпите.
- **Модульный гоночный HUD (7 панелей):** **Скорость / RPM / Передача / Turbo / FPS**, **Таймер / Круги / Респавны**, **Чекпоинты / Сплит**, **Позиция / Медали**, **Монитор 4 колёс / сцепления / покрытия**, **3D-компас до чекпоинта / финиша** и **Всплывающая полоса сплита** — с перетаскиванием рукой, сохранением под каждую модель авто, настройкой прозрачности, минималистичным стилем без рамок, режимом «Только в салоне» и скрытием стандартного 2D HUD во время гонки (автоматически возвращается на финише, в меню паузы, на подиуме, по `Tab` и вне салона).
- **VR-адаптация редакторов карт и машин:** 6DoF-обзор, перемещение и зум руками, прямое наведение и покраска контроллером, режимы панели UI (`На руке` / `Стол` / `Полный`), карточка подсказок и плавные переходы между редактором и тестовым заездом.
- **5 пресетов камеры и автосохранение профилей:** **Cockpit LHD**, **Cockpit RHD**, **Cockpit Center**, **Hood** и **Game Cam Default** (3-е лицо); настройки сохраняются отдельно под каждый режим и 3D-модель машины в `%USERPROFILE%\Documents\Maniaplanet\tm2_vr.ini` с возможностью сбросить профиль только текущей машины.
- **Скрытие стёкол автомобиля и фикс видимости при трюках:** убирает блики на стёклах в видах из салона и с капота и не даёт кузову исчезать при переворотах.
- **Комфорт и тактильные эффекты (`[EXP]`):** виньетка комфорта, стерео-синхронная инерция головы от перегрузок, поворот взгляда в апекс и тактильные сигналы отсчёта и сплитов.

### Установка и удаление

1. Скачать `d3d11.dll` из [Releases](https://github.com/galolonca/Native-OpenXR-TM2-for-ManiaPlanet/releases).
2. Положить `d3d11.dll` в папку с `ManiaPlanet.exe` (например, `Steam\steamapps\common\ManiaPlanet_TMCanyon\`).
3. Запустить VR-рантайм (Virtual Desktop / SteamVR / Meta Link) и игру обычным способом.

**Удаление:** просто удалить `d3d11.dll` из папки с игрой.

### Управление

Все клавиши и кнопки VR-контроллеров можно переназначить прямо во внутриигровом меню **Настроек VR (`F5` / `Удерж. A`)**, включая пресет **Компакт (60%/80%)** (`Alt + Стрелки / W / S / R`) для клавиатур без Numpad.

#### Клавиатура (по умолчанию)

| Клавиша | Действие |
| :--- | :--- |
| `F5` | Открыть / закрыть меню настроек VR |
| `F6` | Цикл VR-разрешения (`1.0x` → `1.25x` → `0.85x` → Desktop) |
| `F7` | Переключение левого / правого руля (`LHD` ↔ `RHD`) |
| `F8` | Рецентрирование позы VR, меню и HUD |
| `F9` | Переключение `Auto (6DoF + UI)` ↔ `Quad (киноэкран)` |
| `F10` | Переключение пресетов камеры (`LHD` → `RHD` → `Center` → `Hood` → `Default`) |
| `F11` | Цикл фиксации горизонта (`0%` / `35%` / `70%` / `100%`) |
| `F12` | Переключение гоночного HUD (`Cockpit-Fixed` ↔ `Head-Locked`) |
| `Numpad 4 / 6` | Сдвиг камеры влево / вправо |
| `Numpad 8 / 2` | Сдвиг камеры вверх / вниз |
| `Numpad + / -` | Сдвиг камеры вперёд / назад |
| `Numpad 5` | Сброс смещения камеры для текущего пресета |

#### VR-контроллеры (по умолчанию)

| Режим и ввод | Действие |
| :--- | :--- |
| **Всегда:** `Удерж. A` (`0.35с`, клик = `A`) | Открыть / закрыть меню настроек VR (настраивается в **Контроллеры**) |
| **Меню:** Лазерная указка + курок | Наведение и клик по интерфейсу |
| **Гонка:** Левый стик или `Grip` воздушного руля | Руль (стик или 3D-руль в салоне одной/двумя руками) |
| **Гонка:** `П.Курок` / `Л.Курок` и `П.Стик` | Газ / Тормоз и D-Pad |
| **Гонка:** `L3` / `Y` / `R3` | Рецентрирование / `LHD` ↔ `RHD` / Смена пресета (настраивается) |
| **Редактор карт:** `Стики`, `1 Grip`, `2 Grips` | Движение / орбита, тащить сцену, зум руками (`R3` — режим UI) |
| **Редактор карт:** `П/Л Курок`, `A/B`, `X/Y` | Ставить / удалить, поворот / ПКМ, отмена / повтор |
| **Редактор авто:** `П/Л Курок`, `A/B`, `X/Y` | Красить / поворот `+90°`, симметрия / пипетка, отмена / повтор (`1/2 Grips` — орбита/зум) |

### Требования и совместимость

- Протестировано на Steam-версии **ManiaPlanet 4 (`x64`, `2019.11.19.1850`)** + Virtual Desktop (OpenXR).
- Требуется активный 64-битный OpenXR-рантайм.

### Сборка из исходников

- **Требования:** Windows x64, Visual Studio 2022 (Desktop development with C++, `ml64`, Windows SDK).
- Запустить `build.bat` в корне репозитория; готовый прокси соберётся в `bin\d3d11.dll`.

### Авторы и лицензия

- **Авторы:** [galolonca](https://github.com/galolonca) и Antigravity (Google DeepMind)
- Распространяется под лицензией [MIT License](LICENSE).
- Использует [MinHook](https://github.com/TsudaKageyu/minhook) (BSD-2-Clause) и заголовки Khronos [OpenXR SDK](https://github.com/KhronosGroup/OpenXR-SDK) (Apache-2.0).
- Встроенная 3D-геометрия контроллеров (`src/vr_controller_mesh_data.h`) основана на ассете `UniversalController.fbx` из Unity XR Interaction Toolkit Starter Assets (Unity Companion License).
