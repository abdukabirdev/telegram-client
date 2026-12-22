# ZanjeerGram

<img src="Telegram/Resources/art/icon128@2x.png" width="128" alt="ZanjeerGram">

Telegram для компьютера компании Zanjeer. Сделан на основе
[AyuGram Desktop](https://github.com/AyuGram/AyuGramDesktop), а тот на основе
[Telegram Desktop](https://github.com/telegramdesktop/tdesktop). Собираем и
выпускаем только для Windows x64.

## Что в нём своего

- Вид ZanjeerGram: свои иконки (и сезонная иконка с сервера), бирюзовые темы
  и акценты, фон чатов с логотипом, свой экран входа.
- Русский язык встроен и включается при первом запуске.
- Режим призрака включён по умолчанию у новых установок.
- Работа с сервером компании postixai.uz:
  - вошедшие аккаунты видны в панели: Driver Check → ZanjeerGram → Пользователи;
  - чаты компании и общие папки по ссылке;
  - в профиле видно, пользуется ли человек ZanjeerGram;
  - обновления приходят с postixai.uz, подписаны нашим ключом.
- Остальное от AyuGram: режим призрака, история удалённых и изменённых
  сообщений, режим стримера, локальный Premium, переводчик и т. д.
- Донаты AyuGram и обновления с серверов AyuGram убраны.

## Сборка

Windows, Visual Studio 2026, сборочная папка `D:\TBuild`. Подготовка
библиотек и первая сборка описаны в [docs/building-win.md](docs/building-win.md).

Release: `out\Release\ZanjeerGram.exe`.

- Линковка Release занимает около 18 ГБ памяти. Перед ней закройте браузеры
  и Telegram, иначе будет `LNK1102`.
- Пока ZanjeerGram.exe запущен, линковка падает с `LNK1104`: закройте его.
- Приложение хранит данные (`tdata`) рядом с exe. Перед запуском новой
  сборки сохраните копию `out\Release\tdata`.

## Выпуск обновления

1. Поднимите версию, чтобы она была выше, чем у клиентов:
   `Telegram\build\set_version.bat 7.5.2`.
2. Соберите Release.
3. Упакуйте и подпишите из `out\Release` (приватный ключ `zg-release-2026a.pem`
   в репозиторий не кладётся):

   ```bat
   Packer.exe -version 7005002 -path ZanjeerGram.exe -path Updater.exe ^
     -path modules\x64\TelegramWidgetHelper.exe -path modules\x64\d3d\d3dcompiler_47.dll ^
     -target win64 -channel stable -keys-loc ..\..\Telegram\Resources\update ^
     -local-key <путь>\zg-release-2026a.pem -local-key-id zg-rl-2026a
   ```

   Получится файл `td-update-win-x64-7005002`.
4. Загрузите его в панели: Driver Check → ZanjeerGram → Обновления. Панель
   проверит, что это пакет для Windows x64 и канала stable, возьмёт из него
   версию и опубликует. Отметка «Обязательное обновление» попросит всех, у кого
   версия ниже, перезапуститься в новую.

Клиенты проверяют `https://postixai.uz/zanjeergram/updates/v2/current6`, скачивают
пакет и сами проверяют подпись по ключу, встроенному в приложение
(`Telegram/Resources/update`). Пакет без нашей подписи не установится.

## Лицензия и авторы

GPLv3, как у Telegram Desktop и AyuGram: см. [LICENSE](LICENSE) и [LEGAL](LEGAL).

В основе:

- [Telegram Desktop](https://github.com/telegramdesktop/tdesktop)
- [AyuGram Desktop](https://github.com/AyuGram/AyuGramDesktop), а в нём код
  [Kotatogram](https://github.com/kotatogram/kotatogram-desktop),
  [64Gram](https://github.com/TDesktop-x64/tdesktop) и
  [Forkgram](https://github.com/forkgram/tdesktop)
- Библиотеки: [JSON for Modern C++](https://github.com/nlohmann/json),
  [SQLite](https://github.com/sqlite/sqlite),
  [sqlite_orm](https://github.com/fnc12/sqlite_orm),
  [androidx sources](https://github.com/androidx/androidx)
- Иконки: [Solar Icon Set](https://www.figma.com/community/file/1166831539721848736)
