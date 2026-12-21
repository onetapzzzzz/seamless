<a name="top"></a>
<div align="center">

# Seamless

**Two computers, one mouse.** Move the cursor across the edge of your screen to use the computer next to you. Drag files across the same edge to copy them. On supported setups, you can also pull over a single app window and use it while the app keeps running on the original computer.

[![English](https://img.shields.io/badge/English-24292f?style=for-the-badge)](#english) [![Русский](https://img.shields.io/badge/%D0%A0%D1%83%D1%81%D1%81%D0%BA%D0%B8%D0%B9-24292f?style=for-the-badge)](#russian)

<a name="english"></a>

## English

[![Download for macOS](https://img.shields.io/badge/macOS-24292f?style=for-the-badge&logo=apple&logoColor=white)](https://github.com/onetapzzzzz/seamless/releases/download/Seamless_v0.12.0/Seamless-0.12.0-macOS.zip) [![Download for Windows](https://img.shields.io/badge/Windows-0969da?style=for-the-badge)](https://github.com/onetapzzzzz/seamless/releases/download/Seamless_v0.12.0/Seamless-0.12.0.exe) [![Download for Linux x86_64](https://img.shields.io/badge/Linux_x86__64-e3b341?style=for-the-badge&logo=linux&logoColor=black)](https://github.com/onetapzzzzz/seamless/releases/download/Seamless_v0.12.0/Seamless-0.12.0-Linux-x86_64)

**Preview 0.12.0** · [Release notes and all downloads](https://github.com/onetapzzzzz/seamless/releases/tag/Seamless_v0.12.0)

[![Setup](https://img.shields.io/badge/Setup-0969da?style=flat-square)](#en-setup) [![Controls](https://img.shields.io/badge/Use-0969da?style=flat-square)](#en-use) [![Compatibility](https://img.shields.io/badge/Compatibility-0969da?style=flat-square)](#en-compatibility) [![Build from source](https://img.shields.io/badge/Build-0969da?style=flat-square)](#en-build)

[What’s new](#en-changes) · [Network](#en-network) · [Report a bug](#en-feedback) · [Русский](#russian)

<a name="en-setup"></a>
</div>

### Set up two computers

1. Download **0.12.0** for each computer. On macOS, unzip the archive and open the app. On Windows, run the `.exe`. On Linux x86_64, make the downloaded file executable and run it from its folder:

   ```sh
   chmod +x ./Seamless-0.12.0-Linux-x86_64
   ./Seamless-0.12.0-Linux-x86_64
   ```

2. Put both computers on the same trusted local network. Allow local network access if prompted.
3. Open Seamless on both computers. If they don’t connect automatically, look for the other computer in Settings and select it if it appears.
4. Set the screen positions to match your desk. If the second computer is on the right, select **right** on the first and **left** on the second.
5. On macOS, allow Seamless in **System Settings → Privacy & Security → Accessibility**. If prompted, also allow Input Monitoring. To share a window from macOS, allow Screen Recording.

<a name="en-use"></a>

### Mouse, files and windows

- **Mouse.** Move the pointer across the configured edge of the primary display with the mouse buttons released. Click, scroll or drag on the other computer. Move back across the edge or press `Esc` to return. You can turn off mouse sharing in Settings. Outside a shared window, the keyboard stays on its own computer.
- **Files and folders.** Drag a selection from Finder or File Explorer across the edge, then drop it into a folder or onto the desktop on the other computer. Transfers go both ways and leave the originals in place. Press `Esc` before dropping to cancel. You can also drop files into Seamless to send them to the receiving computer’s `Downloads/Seamless` folder. For Finder and File Explorer, the documented limit is 64 items per drag; empty folders are kept, but symbolic links and Windows reparse points are skipped.
- **App windows.** On supported setups, drag a window by its title bar to the configured edge and release it. You can use the mouse and keyboard in the remote view. The app itself stays on the source computer. For a maximized window or one without a title bar, try `Alt + Shift + F10` on Windows or `Option + Shift + F10` on macOS while the window is active. Close the remote view or press the shortcut again on the source to stop sharing.

<a name="en-compatibility"></a>

### Compatibility

- **Computer pairs.** Seamless is designed for two computers, not just Mac + Windows. Mac↔Mac and Windows↔Windows are also intended setups. The availability of mouse sharing, files, window control and audio should be checked separately for each pair.
- **Linux.** The preview includes a Linux x86_64 download. Supported distributions, X11/Wayland behavior and feature coverage aren’t specified in the release notes.
- **Window and audio sharing.** Sharing a window from a Mac requires macOS 13 or later. Mac audio capture requires macOS 14.2 or later; Windows app audio capture requires build 20348 or later. Protected video and exclusive fullscreen apps may not work.
- **Windows input.** Mouse sharing does not cover the lock screen, secure desktop or apps running with elevated privileges.

<a name="en-changes"></a>

### What changed in 0.12.0

- Added a Linux x86_64 build and a language selector in Settings.
- Window sharing flickers less. The frame-rate cap is now **60 FPS** instead of 25; the actual rate depends on your setup. Unchanged frames are no longer sent again.
- The source window minimizes during sharing and restores afterward. If the system stops capturing a minimized window, Seamless switches to a fallback.
- If a transfer fails, the queue pauses and shows which file failed and why. Fix the issue and select **Retry**. Files already delivered aren’t sent again.
- The macOS release uses a persistent app signature to avoid repeated Accessibility prompts. The first-time permission is still required.

<a name="en-network"></a>

### Network and pairing

Use Seamless on a trusted local network. If the other computer isn’t listed, make sure both devices are on the same network and that the firewall allows Seamless. Guest Wi-Fi can prevent devices from seeing each other. To switch computers, forget the saved peer in Settings.

In the public macOS and Windows source, paired sessions are encrypted with Noise. Device discovery uses UDP; transfers use TCP port `42761`. In builds made from that source, you can set `SEAMLESS_PEER` to the other computer’s IPv4 address before launch if broadcast discovery is blocked.

<a name="en-build"></a>

### Build from the public source

The public checkout has packaging scripts for macOS and Windows. It currently declares version **0.10.0** in [Cargo.toml](https://github.com/onetapzzzzz/seamless/blob/main/Cargo.toml). The commands below package the checked-out source, not the **0.12.0** binaries attached to the release. There’s no Linux packaging script in this checkout.

Both clients share a Rust core. The macOS client uses Objective-C and AppKit; the Windows client uses C and Win32.

**macOS.** Install Rust, Xcode Command Line Tools and Python 3. From the repository root:

```sh
./scripts/package-mac.sh
```

The script writes a locally signed `.app` and a ZIP to `dist/`.

**Windows.** Install Rust with the MSVC toolchain, Visual Studio Build Tools with C++ and Windows SDK components, and Python 3. From the repository root:

```powershell
py -3 scripts/package.py
```

The script writes a versioned `.exe` to `dist/`.

<a name="en-feedback"></a>

### Feedback

[Open an issue](https://github.com/onetapzzzzz/seamless/issues/new) with the Seamless version on both computers, the OS versions, what you tried and what happened. On Linux, add your distro and whether you use X11 or Wayland. Remove private information from logs or screenshots before posting.

[Back to top](#top) · [Русский](#russian)

---

<a name="russian"></a>
<div align="center">

## Русский

**Два компьютера, одна мышь.** Переведи курсор через край экрана, чтобы управлять соседним компьютером. Через тот же край можно перетаскивать файлы. На совместимых компьютерах можно перетащить и окно приложения: оно откроется на втором экране, а само приложение останется запущенным на первом.

[![Скачать для macOS](https://img.shields.io/badge/macOS-24292f?style=for-the-badge&logo=apple&logoColor=white)](https://github.com/onetapzzzzz/seamless/releases/download/Seamless_v0.12.0/Seamless-0.12.0-macOS.zip) [![Скачать для Windows](https://img.shields.io/badge/Windows-0969da?style=for-the-badge)](https://github.com/onetapzzzzz/seamless/releases/download/Seamless_v0.12.0/Seamless-0.12.0.exe) [![Скачать для Linux x86_64](https://img.shields.io/badge/Linux_x86__64-e3b341?style=for-the-badge&logo=linux&logoColor=black)](https://github.com/onetapzzzzz/seamless/releases/download/Seamless_v0.12.0/Seamless-0.12.0-Linux-x86_64)

**Предварительная версия 0.12.0** · [Что изменилось и все файлы релиза](https://github.com/onetapzzzzz/seamless/releases/tag/Seamless_v0.12.0)

[![Установка](https://img.shields.io/badge/%D0%A3%D1%81%D1%82%D0%B0%D0%BD%D0%BE%D0%B2%D0%BA%D0%B0-0969da?style=flat-square)](#ru-setup) [![Управление](https://img.shields.io/badge/%D0%A3%D0%BF%D1%80%D0%B0%D0%B2%D0%BB%D0%B5%D0%BD%D0%B8%D0%B5-0969da?style=flat-square)](#ru-use) [![Совместимость](https://img.shields.io/badge/%D0%A1%D0%BE%D0%B2%D0%BC%D0%B5%D1%81%D1%82%D0%B8%D0%BC%D0%BE%D1%81%D1%82%D1%8C-0969da?style=flat-square)](#ru-compatibility) [![Сборка](https://img.shields.io/badge/%D0%A1%D0%B1%D0%BE%D1%80%D0%BA%D0%B0-0969da?style=flat-square)](#ru-build)

[Что нового](#ru-changes) · [Сеть](#ru-network) · [Сообщить об ошибке](#ru-feedback) · [English](#english)

<a name="ru-setup"></a>
</div>

### Как подключить два компьютера

1. Скачай **0.12.0** для каждого компьютера. На macOS распакуй ZIP и открой приложение. На Windows запусти `.exe`. На Linux x86_64 дай скачанному файлу право на запуск и открой его из папки, куда он скачался:

   ```sh
   chmod +x ./Seamless-0.12.0-Linux-x86_64
   ./Seamless-0.12.0-Linux-x86_64
   ```

2. Подключи оба компьютера к одной доверенной локальной сети. Если система попросит разрешить доступ к локальной сети, разреши.
3. Открой Seamless на обоих компьютерах. Если они не соединились сами, найди второй компьютер в настройках и выбери его, если он отображается.
4. Укажи, где стоят экраны. Если второй компьютер справа, выбери **справа** на первом и **слева** на втором.
5. На macOS разреши Seamless доступ в разделе **Системные настройки → Конфиденциальность и безопасность → Универсальный доступ**. Если система попросит, разреши также мониторинг ввода. Для передачи окна с Mac разреши запись экрана.

<a name="ru-use"></a>

### Мышь, файлы и окна

- **Мышь.** Подведи курсор к настроенному краю основного экрана, не зажимая кнопки. На втором компьютере можно нажимать, прокручивать и перетаскивать. Чтобы вернуться, переведи курсор обратно через край или нажми `Esc`. Управление мышью можно отключить в настройках. Вне режима управления окном клавиатура работает только на своём компьютере.
- **Файлы и папки.** Перетащи выделенное из Finder или Проводника через край экрана и отпусти в папке или на рабочем столе другого компьютера. Передача работает в обе стороны, оригиналы остаются на месте. Чтобы отменить передачу, нажми `Esc`, пока не отпустил кнопку. Можно также бросить файлы в окно Seamless: на втором компьютере они появятся в `Downloads/Seamless` («Загрузки → Seamless»). Для Finder и Проводника в документации указан лимит 64 элемента за одно перетаскивание. Пустые папки сохраняются, а символические ссылки и точки повторной обработки Windows пропускаются.
- **Окна приложений.** На совместимых компьютерах потяни окно за заголовок к настроенному краю и отпусти. В окне на втором экране работают мышь и клавиатура. Само приложение остаётся запущенным на исходном компьютере. Если окно развёрнуто или у него нет заголовка, попробуй `Alt + Shift + F10` на Windows или `Option + Shift + F10` на macOS, пока окно активно. Чтобы завершить трансляцию, закрой окно на втором экране или нажми то же сочетание на исходном компьютере.

<a name="ru-compatibility"></a>

### Совместимость

- **Пары компьютеров.** Seamless рассчитан не только на Mac + Windows: предусмотрены и пары Mac↔Mac и Windows↔Windows. Работу мыши, передачи файлов, управления окном и звука стоит проверять отдельно для каждой пары.
- **Linux.** В релизе есть тестовая сборка для Linux x86_64. В заметках к релизу пока не указано, какие дистрибутивы и функции поддерживаются и как сборка работает с X11 и Wayland.
- **Окна и звук.** Для передачи окна с Mac нужна macOS 13 или новее. Для захвата звука нужна macOS 14.2 или новее, а на Windows нужна сборка 20348 или новее. Защищённое видео и приложения в эксклюзивном полноэкранном режиме могут не работать.
- **Ввод на Windows.** Управление мышью не работает на экране блокировки, защищённом рабочем столе и в приложениях, запущенных с повышенными правами.

<a name="ru-changes"></a>

### Что изменилось в 0.12.0

- Появилась сборка для Linux x86_64 и переключение языка в настройках.
- Окна меньше мерцают. Лимит кадров поднялся с 25 до **60 FPS**, фактическая частота зависит от компьютеров и сети. Неизменившиеся кадры больше не отправляются повторно.
- Исходное окно сворачивается на время трансляции и восстанавливается после неё. Если система перестаёт захватывать свёрнутое окно, Seamless переходит в запасной режим.
- При ошибке передача приостанавливается. Приложение показывает проблемный файл и причину. После исправления нажми **Повторить**: уже доставленные файлы не отправятся заново.
- В релизе для macOS появилась постоянная подпись приложения, чтобы система не запрашивала универсальный доступ при каждом запуске. При первом запуске разрешение по-прежнему нужно.

<a name="ru-network"></a>

### Сеть и подключение

Используй Seamless в доверенной локальной сети. Если второй компьютер не отображается, проверь, что оба устройства в одной сети и что брандмауэр разрешает работу Seamless. В гостевой Wi-Fi-сети устройства могут не видеть друг друга. Чтобы подключить другой компьютер, удали сохранённую пару в настройках.

В опубликованном коде для macOS и Windows соединение после подключения пары шифруется по протоколу Noise. Поиск устройств работает по UDP, а передача идёт по TCP через порт `42761`. Если поиск по сети заблокирован, в сборках из этого кода можно перед запуском указать IPv4-адрес второго компьютера в переменной `SEAMLESS_PEER`.

<a name="ru-build"></a>

### Сборка из опубликованного кода

В репозитории есть скрипты сборки для macOS и Windows. В [Cargo.toml](https://github.com/onetapzzzzz/seamless/blob/main/Cargo.toml) сейчас указана версия **0.10.0**. Команды ниже собирают код репозитория, а не файлы **0.12.0** со страницы релиза. Скрипта упаковки для Linux в этом коде нет.

У обоих клиентов общее ядро на Rust. Клиент macOS использует Objective-C и AppKit, клиент Windows использует C и Win32.

**macOS.** Установи Rust, Xcode Command Line Tools и Python 3. Из корня репозитория запусти:

```sh
./scripts/package-mac.sh
```

Скрипт сохранит локально подписанное приложение `.app` и ZIP-архив в `dist/`.

**Windows.** Установи Rust с инструментами MSVC, Visual Studio Build Tools с компонентами C++ и Windows SDK, а также Python 3. Из корня репозитория запусти:

```powershell
py -3 scripts/package.py
```

Готовый `.exe` с номером версии появится в `dist/`.

<a name="ru-feedback"></a>

### Как сообщить об ошибке

[Создай issue](https://github.com/onetapzzzzz/seamless/issues/new) и укажи версии Seamless и ОС на обоих компьютерах, что ты сделал и что произошло. Для Linux добавь название дистрибутива и укажи, используешь ли X11 или Wayland. Удали личные данные из логов и скриншотов перед публикацией.

[Наверх](#top) · [English](#english)
