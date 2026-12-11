# Native OpenXR VR Mod for Trackmania² / ManiaPlanet 4

[English](#english) | [Русский](#русский)

---

## English

Native C++ OpenXR 6DoF VR mod for **Trackmania² / ManiaPlanet 4** (`Canyon`, `Stadium`, `Valley`, `Lagoon`, and custom titles/modes).  
Implemented as a standalone `d3d11.dll` proxy — **no Openplanet**, no external injectors, and no game file patching required.

### Features

- **True 6DoF Stereo via OpenXR:** Works with Virtual Desktop (VDXR), SteamVR, and Oculus/Meta OpenXR runtimes.
- **Native VR Headset Resolution:** Renders at the headset's VR resolution instead of stretching a 1080p desktop window (with on-the-fly resolution scale cycling).
- **3D ManiaPlanet Menu:** Preserves the original sky/clouds environment with aligned cursor and VR laser hitboxes.
- **VR Controller Support & 3D Models:** Articulated 3D VR controller models with a 3D laser pointer in menus and pause screens (automatically hidden during races; toggleable via `showControllersInMenu` in `tm2_vr.ini`) + driving controls via an XInput bridge with haptic vibration, without interfering with keyboard or physical gamepad bindings.
- **5 Camera Presets:** **Cockpit LHD** (left-hand drive), **Cockpit RHD** (right-hand drive), **Cockpit Center** (Formula), **Hood**, and **Game Cam Default** (3rd-person).
- **Per-Mode Camera Profiles:** Automatically saves camera offsets, preset selection, and horizon-lock settings separately for each mode/title (including custom ones) in `%USERPROFILE%\Documents\Maniaplanet\tm2_vr.ini`.
- **Car Window Glass Hiding:** Removes distracting windshield/window reflections in Cockpit and Hood presets while keeping glass intact in 3rd-person view.
- **Stunt Car Visibility Fix:** Prevents the car mesh from disappearing during stunts and flips.
- **Configurable In-Race HUD:** Switch between Cockpit-Fixed and Head-Locked race HUD anchoring.

### Installation & Uninstall

1. Download `d3d11.dll` from [Releases](https://github.com/galolonca/Native-OpenXR-TM2-for-ManiaPlanet/releases).
2. Copy `d3d11.dll` into your game directory next to `ManiaPlanet.exe` (for example, `Steam\steamapps\common\ManiaPlanet_TMCanyon\`).
3. Start your OpenXR runtime (Virtual Desktop / SteamVR / Meta Link) and launch the game normally.

**Uninstall:** Simply delete `d3d11.dll` from the game directory.

### Controls

#### Keyboard

| Key | Action |
| :--- | :--- |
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

#### VR Controllers

| Input | Action |
| :--- | :--- |
| **Menu:** Laser pointer (either hand) + Trigger | Point and click menu elements |
| **Driving:** Left Stick | Steering |
| **Driving:** Right Trigger / Left Trigger | Accelerate / Brake |
| **Driving:** Right Stick | D-Pad (menu & camera navigation) |
| **Driving:** `A` / `B` / `X` / `Menu` / `Grip` | Gamepad buttons (`A` / `B` / `X` / `Start` / `LB` & `RB`) + haptic feedback |
| **Shortcut:** `L3` (Left Stick Click) | Recenter VR pose, menu, and HUD |
| **Shortcut:** `Y` | Toggle Cockpit `LHD` ↔ `RHD` |
| **Shortcut:** `R3` (Right Stick Click) | Cycle camera preset |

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
Полностью нативный `d3d11.dll`-прокси: **без Openplanet**, без сторонних инъекторов и без патчинга файлов игры.

### Основные возможности

- **Настоящее 6DoF-стерео через OpenXR:** работает с Virtual Desktop (VDXR), SteamVR и Oculus/Meta OpenXR.
- **Нативное разрешение VR-шлема:** рендер в VR-разрешении вместо растягивания 1080p с монитора (с переключением масштаба на лету).
- **3D-меню ManiaPlanet:** сохраняет оригинальное окружение (небо/облака) и корректные хитбоксы курсора.
- **Поддержка VR-контроллеров и 3D-модели:** анимированные 3D-модели VR-контроллеров с 3D-лазером во всех меню и на паузе (автоматически скрываются в гонке; настраивается параметром `showControllersInMenu` в `tm2_vr.ini`) + вождение через XInput-мост с виброотдачей, не конфликтует с клавиатурой и обычным геймпадом.
- **5 пресетов камеры:** **Cockpit LHD** (левый руль), **Cockpit RHD** (правый руль), **Cockpit Center**, **Hood** (капот) и **Game Cam Default** (3-е лицо).
- **Автосохранение позиций камеры для каждого режима:** выбранный пресет, смещения и фиксация горизонта сохраняются отдельно для каждого режима / тайтла (включая кастомные) в `%USERPROFILE%\Documents\Maniaplanet\tm2_vr.ini`.
- **Скрытие стёкол автомобиля:** убирает мешающие отражения и блики в видах из салона и с капота, сохраняя стёкла на виде от 3-го лица.
- **Фикс видимости машины при трюках:** убирает отключение отрисовки кузова при переворотах и прыжках.
- **Настраиваемый HUD в гонке:** переключение между фиксацией в кабине и привязкой к взгляду.

### Установка и удаление

1. Скачать `d3d11.dll` из [Releases](https://github.com/galolonca/Native-OpenXR-TM2-for-ManiaPlanet/releases).
2. Положить `d3d11.dll` в папку с `ManiaPlanet.exe` (например, `Steam\steamapps\common\ManiaPlanet_TMCanyon\`).
3. Запустить VR-рантайм (Virtual Desktop / SteamVR / Meta Link) и игру обычным способом.

**Удаление:** просто удалить `d3d11.dll` из папки с игрой.

### Управление

#### Клавиатура

| Клавиша | Действие |
| :--- | :--- |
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

#### VR-контроллеры

| Ввод | Действие |
| :--- | :--- |
| **Меню:** Лазерная указка (любой рукой) + курок | Наведение и клик по интерфейсу |
| **Гонка:** Левый стик | Руль |
| **Гонка:** Правый курок / Левый курок | Газ / Тормоз |
| **Гонка:** Правый стик | D-Pad (навигация в меню и камеры) |
| **Гонка:** `A` / `B` / `X` / `Menu` / `Grip` | Кнопки геймпада (`A` / `B` / `X` / `Start` / `LB` и `RB`) + вибрация |
| **Шорткат:** `L3` (нажатие на левый стик) | Рецентрирование позы VR, меню и HUD |
| **Шорткат:** `Y` | Переключение левого / правого руля (`LHD` ↔ `RHD`) |
| **Шорткат:** `R3` (нажатие на правый стик) | Переключение пресета камеры |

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
