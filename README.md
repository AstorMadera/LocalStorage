# LocalStorage

**English** · [Українська](#українська)

LocalStorage keeps an up-to-date copy of chosen folders of your computer on an external drive.
It is a one-way backup: after a sync the drive holds exactly what the computer holds, and the
next sync copies only new and changed files. Everything on the drive stays ordinary files and
folders that you can open in Explorer, even without the program.

## Download

Get `LocalStorage-<version>-setup.exe` from the
[latest release](https://github.com/AstorMadera/LocalStorage/releases/latest).

- Windows 10 or 11, 64-bit.
- Installs for the current user, no administrator rights needed (installing for all users is
  offered as an option).
- The installer is not code-signed, so Windows SmartScreen may warn about it: choose
  **More info → Run anyway**.
- The user interface is in Ukrainian for now; an English interface is planned for the next
  version.

## What it does

- **Categories.** A category is a set of folders that go into one folder on the backup drive
  with the same rules. Each folder becomes a subfolder there:

  ```
  E:\Projects\App\...        copy of C:\Work\App
  E:\Projects\Docs\...       copy of D:\Docs
  E:\Projects\_Видалені\...  deleted files (optional)
  E:\Projects\_Версії\...    previous versions of changed files (optional)
  ```

- **The drive is recognised by itself, not by its letter**: a hidden `.localstorage` folder on
  it holds the list of copied files and the description of each category.
- **Several computers, one drive.** Every category description on the drive records the
  computer its folders come from. A computer is recognised by its Windows id, so it stays the
  same after reinstalling the program. If the settings on a computer are lost, its categories
  are restored from the drive automatically; folders of other computers are never touched.
- **When to sync**: on demand, as soon as the drive is connected, every N hours, daily or
  weekly. A missed run starts when the drive appears.
- **Safe by design.** Files on the computer are only read, never changed. Each file is written
  to a temporary file first and only then replaces the old copy, so pulling the drive out never
  leaves half-written files. Empty or missing source folders never wipe their copy, and a sync
  that would change or delete more than 30 % of the copy stops and asks you first.
- **Deleted and changed files**: either removed from the copy (the drive holds the latest state
  only) or kept in `_Видалені` and `_Версії` (1 to 10 previous versions).
- **Restore** files or whole folders back to their place or to any folder; existing files are
  never overwritten without your choice.
- **Verify the copy**: a quick check (sizes and times) or a full check by SHA-256 checksums,
  with a repair of what is found.
- **Excludes** per category; ready sets for Qt/C++, Python, Node and temporary files are filled
  in automatically.
- Plan preview before a sync, progress with pause and cancel, background change checks that
  yield to your work, tray icon, run history, safe eject, light and dark themes.

## Quick start

1. Install and run LocalStorage. A first-run wizard opens.
2. Connect the external drive and pick it in the list; give it a name.
3. Name the category and add folders (the **Додати теки...** button, or drag them from
   Explorer).
4. Choose when to copy: automatically when the drive is connected (recommended) or only when
   you press **Синхронізувати** (Sync).
5. Press **Готово** (Done). The first copy may take a while; do not disconnect the drive until
   it ends.

Later: **Синхронізувати** copies the changes; **Ще → Відновити файли...** restores files;
**Ще → Перевірити копію...** checks the copy; **Безпечно вийняти диск** ejects the drive
safely.

The full user guide (Ukrainian) is in [docs/help.uk.md](docs/help.uk.md).

## Where the data is

- Settings, run history and diagnostic logs: `%APPDATA%\LocalStorage`.
- On the backup drive, the hidden `.localstorage` folder: the drive label, the list of copied
  files and the description of each category with the computer it belongs to.
- Uninstalling keeps these settings and never touches the copies on the backup drives.

## License

MIT, see [LICENSE](LICENSE).

---

## Українська

LocalStorage призначена для підтримання актуальної резервної копії вибраних тек комп'ютера на
зовнішньому диску. Копіювання здійснюється в одному напрямку: після синхронізації вміст копії
на диску відповідає вмісту тек на комп'ютері, а під час наступних синхронізацій копіюються
лише нові та змінені файли. Копія зберігається у вигляді звичайних файлів і тек, тому доступ
до неї можливий засобами Провідника Windows без використання програми.

### Завантаження

Інсталятор `LocalStorage-<версія>-setup.exe` розміщено на сторінці
[останнього випуску](https://github.com/AstorMadera/LocalStorage/releases/latest).

- Системні вимоги: Windows 10 або 11, 64-розрядна версія.
- Програма встановлюється для поточного користувача без прав адміністратора; передбачено
  також встановлення для всіх користувачів.
- Інсталятор не має цифрового підпису, тому фільтр Windows SmartScreen може показати
  попередження. Для продовження встановлення слід обрати
  **Докладніше → Виконати в будь-якому разі**.
- Інтерфейс програми наразі україномовний; англомовний інтерфейс заплановано в наступній
  версії.

### Функціональні можливості

- **Категорії.** Категорією називається набір тек, які копіюються до однієї теки на диску за
  спільними правилами. Кожна тека категорії розміщується в окремій підтеці.
- **Розпізнавання диска.** Диск розпізнається за службовою прихованою текою `.localstorage`,
  а не за літерою. У цій теці зберігаються перелік скопійованих файлів і опис категорій.
- **Кілька комп'ютерів і один диск.** В описі кожної категорії на диску зазначено комп'ютер,
  з якого скопійовано її теки. Комп'ютер ідентифікується за ідентифікатором Windows, тому
  після перевстановлення програми він розпізнається як той самий. У разі втрати налаштувань
  на комп'ютері його категорії автоматично відновлюються з диска; теки інших комп'ютерів не
  змінюються.
- **Розклад синхронізації:** за командою користувача, під час підключення диска, через задану
  кількість годин, щодня або щотижня. Пропущений запуск виконується після підключення диска.
- **Збереження даних.** Файли на комп'ютері лише зчитуються і ніколи не змінюються. Кожен файл
  спочатку записується до тимчасового файла і лише після цього замінює попередню копію, тому
  від'єднання диска під час роботи не призводить до появи частково записаних файлів. Порожня
  або відсутня тека не спричиняє видалення своєї копії. Синхронізація, яка змінила б або
  видалила понад 30 % файлів копії, призупиняється до підтвердження користувачем.
- **Опрацювання видалених і змінених файлів.** Видалені файли або вилучаються з копії (на диску
  зберігається лише останній стан), або переносяться до теки `_Видалені`. Для змінених файлів
  можна зберігати від 1 до 10 попередніх версій у теці `_Версії`.
- **Відновлення** файлів і тек у вихідне розташування або до довільної теки. Наявні файли
  перезаписуються лише за рішенням користувача.
- **Перевірка цілісності копії:** швидка (за розміром і часом зміни файлів) або повна (за
  контрольними сумами SHA-256) з подальшим виправленням виявлених розбіжностей.
- **Винятки** задаються для кожної категорії окремо; для проєктів Qt/C++, Python, Node і для
  тимчасових файлів типові винятки додаються автоматично.
- Попередній перегляд плану синхронізації, відображення перебігу роботи з можливістю
  призупинення та скасування, фонова перевірка змін зі зниженим пріоритетом, значок в області
  сповіщень, журнал запусків, безпечне від'єднання диска, світла й темна теми оформлення.

### Початок роботи

1. Встановити та запустити LocalStorage. Під час першого запуску відкривається майстер
   початкового налаштування.
2. Підключити зовнішній диск, обрати його в переліку та задати йому назву.
3. Задати назву категорії та додати теки кнопкою «Додати теки...» або перетягуванням із
   Провідника.
4. Обрати режим копіювання: автоматично під час підключення диска (рекомендовано) або лише за
   командою «Синхронізувати».
5. Натиснути «Готово». Перше копіювання може тривати значний час; до його завершення диск не
   слід від'єднувати.

Основні команди: «Синхронізувати» (копіювання змін), «Ще» → «Відновити файли...»
(відновлення), «Ще» → «Перевірити копію...» (перевірка цілісності), «Безпечно вийняти диск»
(підготовка диска до від'єднання).

Повний посібник користувача наведено в [docs/help.uk.md](docs/help.uk.md).

### Розташування даних

- Налаштування, журнал запусків і файли діагностики зберігаються в теці
  `%APPDATA%\LocalStorage`.
- На диску для копій у прихованій теці `.localstorage` зберігаються мітка диска, перелік
  скопійованих файлів і опис кожної категорії із зазначенням комп'ютера, якому вона належить.
- Під час видалення програми налаштування зберігаються, а копії на дисках не змінюються.

### Ліцензія

MIT, див. [LICENSE](LICENSE).
