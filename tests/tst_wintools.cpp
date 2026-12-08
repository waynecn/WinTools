#include "domain/browser_catalog.h"
#include "domain/command_builder.h"
#include "domain/config.h"
#include "domain/config_store.h"
#include "domain/interfaces.h"
#include "domain/launch_planner.h"
#include "domain/logger.h"
#include "domain/path_resolver.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QTemporaryDir>
#include <QtTest>

namespace {

class FakeEnvironment : public IEnvironment
{
public:
    QHash<QString, QString> values;

    QString expand(const QString &value) const override
    {
        QString result = value;
        for (auto it = values.cbegin(); it != values.cend(); ++it) {
            result.replace(QStringLiteral("%") + it.key() + QStringLiteral("%"), it.value());
        }
        return result;
    }
};

class FakeFileSystem : public IFileSystem
{
public:
    QSet<QString> files;
    QSet<QString> dirs;

    static QString norm(const QString &path)
    {
        return QDir::cleanPath(path).toLower();
    }

    bool existsFile(const QString &path) const override { return files.contains(norm(path)); }
    bool existsDir(const QString &path) const override { return dirs.contains(norm(path)); }
    QString canonicalPath(const QString &path) const override { return QDir::cleanPath(path); }
};

class FakeEnumerator : public IProcessEnumerator
{
public:
    QStringList paths;

    QStringList runningExecutablePaths() const override { return paths; }
};

class FakeRegistry : public IRegistry
{
public:
    QHash<QString, QStringList> children;
    QHash<QString, QString> values;

    QStringList childKeys(const QString &path) const override { return children.value(path); }
    QString defaultValue(const QString &path) const override { return values.value(path); }
    QString value(const QString &path, const QString &name) const override
    {
        return values.value(path + QLatin1Char('|') + name);
    }
};

class FakeClock : public IClock
{
public:
    QDateTime value;

    QDateTime now() const override { return value; }
};

QByteArray readAll(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return QByteArray();
    }
    return file.readAll();
}

void writeAll(const QString &path, const QByteArray &data)
{
    QFile file(path);
    if (file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        file.write(data);
    }
}

bool loadConfigFile(const QString &path, Config *config)
{
    const QJsonDocument document = QJsonDocument::fromJson(readAll(path));
    return document.isObject() && Config::fromJson(document.object(), config);
}

Item makeItem(ItemType type, const QString &name)
{
    Item item = Item::make(type);
    item.name = name;
    return item;
}

} // namespace

class TestWinTools : public QObject
{
    Q_OBJECT

private slots:
    void itemRoundTrip();
    void configRoundTripKeepsOrder();
    void configStoreCreatesDefault();
    void configStoreCreatesBackup();
    void configStoreRecoversFromBackup();
    void configStoreResetsWhenBothCorrupt();
    void configStoreRefusesNewerVersion();
    void configStoreMigratesOlderVersion();
    void configStoreSaveFailure();
    void pathResolverExpandsEnvironment();
    void pathResolverClassifies();
    void pathResolverNormalizesCase();
    void commandBuilderUsesFlags();
    void commandBuilderUsesCustomWorkingDirectory();
    void browserCatalogDetects();
    void browserCatalogExtractsExecutable();
    void launchPlannerDeduplicatesApplications();
    void launchPlannerForceRelaunch();
    void launchPlannerCommandAction();
    void loggerWritesDatedFile();
    void loggerPrunesOldFiles();
};

void TestWinTools::itemRoundTrip()
{
    Item item = Item::make(ItemType::Command);
    item.name = QStringLiteral("开发服务");
    item.command = QStringLiteral("npm run dev");
    item.workingDir = QStringLiteral("%USERPROFILE%\\dev");
    item.keepConsole = true;

    Item parsed;
    QString error;
    QVERIFY2(Item::fromJson(item.toJson(), &parsed, &error), qPrintable(error));
    QVERIFY(parsed.id == item.id);
    QVERIFY(parsed.type == item.type);
    QCOMPARE(parsed.name, item.name);
    QCOMPARE(parsed.command, item.command);
    QCOMPARE(parsed.workingDir, item.workingDir);
    QCOMPARE(parsed.keepConsole, true);
}

void TestWinTools::configRoundTripKeepsOrder()
{
    Config config = Config::makeDefault();
    config.groups.first().name = QStringLiteral("工作");

    Group daily = Group::makeDefault();
    daily.name = QStringLiteral("日常");
    Item item = makeItem(ItemType::Url, QStringLiteral("文档"));
    item.url = QStringLiteral("https://example.com");
    daily.items.append(item);
    config.groups.append(daily);

    Config parsed;
    QVERIFY(Config::fromJson(config.toJson(), &parsed));
    QCOMPARE(parsed.groups.size(), 2);
    QCOMPARE(parsed.groups.at(0).name, QStringLiteral("工作"));
    QCOMPARE(parsed.groups.at(1).name, QStringLiteral("日常"));
    QCOMPARE(parsed.groups.at(1).items.size(), 1);
    QCOMPARE(parsed.groups.at(1).items.first().url, QStringLiteral("https://example.com"));
}

void TestWinTools::configStoreCreatesDefault()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    ConfigStore store(dir.filePath(QStringLiteral("config.json")));

    const ConfigStore::LoadResult result = store.load();
    QVERIFY(result.ok);
    QCOMPARE(static_cast<int>(result.status),
             static_cast<int>(ConfigStore::LoadStatus::CreatedDefault));
    QVERIFY(QFileInfo::exists(store.configPath()));

    Config saved;
    QVERIFY(loadConfigFile(store.configPath(), &saved));
    QCOMPARE(saved.groups.size(), 1);
    QCOMPARE(saved.groups.first().name, QStringLiteral("默认"));
    QCOMPARE(saved.schemaVersion, 1);
}

void TestWinTools::configStoreCreatesBackup()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    ConfigStore store(dir.filePath(QStringLiteral("config.json")));

    Config first = Config::makeDefault();
    first.groups.first().name = QStringLiteral("第一版");
    QString error;
    QVERIFY2(store.save(first, &error), qPrintable(error));

    Config second = first;
    second.groups.first().name = QStringLiteral("第二版");
    QVERIFY2(store.save(second, &error), qPrintable(error));

    QVERIFY(QFileInfo::exists(store.backupPath()));
    Config backup;
    QVERIFY(loadConfigFile(store.backupPath(), &backup));
    QCOMPARE(backup.groups.first().name, QStringLiteral("第一版"));
}

void TestWinTools::configStoreRecoversFromBackup()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    ConfigStore store(dir.filePath(QStringLiteral("config.json")));

    Config first = Config::makeDefault();
    first.groups.first().name = QStringLiteral("可恢复");
    QString error;
    QVERIFY2(store.save(first, &error), qPrintable(error));
    Config second = first;
    second.groups.first().name = QStringLiteral("第二版");
    QVERIFY2(store.save(second, &error), qPrintable(error));

    writeAll(store.configPath(), QByteArray("{ this is not json"));

    const ConfigStore::LoadResult result = store.load();
    QVERIFY(result.ok);
    QCOMPARE(static_cast<int>(result.status),
             static_cast<int>(ConfigStore::LoadStatus::RecoveredFromBackup));
    QCOMPARE(result.config.groups.first().name, QStringLiteral("可恢复"));

    const QStringList corruptFiles =
        QDir(dir.path()).entryList({QStringLiteral("config.corrupt-*.json")}, QDir::Files);
    QVERIFY(!corruptFiles.isEmpty());

    Config rewritten;
    QVERIFY(loadConfigFile(store.configPath(), &rewritten));
    QCOMPARE(rewritten.groups.first().name, QStringLiteral("可恢复"));
}

void TestWinTools::configStoreResetsWhenBothCorrupt()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    ConfigStore store(dir.filePath(QStringLiteral("config.json")));
    writeAll(store.configPath(), QByteArray("broken-main"));
    writeAll(store.backupPath(), QByteArray("broken-backup"));

    const ConfigStore::LoadResult result = store.load();
    QVERIFY(result.ok);
    QCOMPARE(static_cast<int>(result.status),
             static_cast<int>(ConfigStore::LoadStatus::ResetAfterCorruption));
    QCOMPARE(result.config.groups.size(), 1);
    QCOMPARE(result.config.groups.first().name, QStringLiteral("默认"));

    const QStringList corruptFiles =
        QDir(dir.path()).entryList({QStringLiteral("config.corrupt-*.json")}, QDir::Files);
    QVERIFY(!corruptFiles.isEmpty());
}

void TestWinTools::configStoreRefusesNewerVersion()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    ConfigStore store(dir.filePath(QStringLiteral("config.json")));

    QJsonObject root;
    root.insert(QStringLiteral("schemaVersion"), 2);
    root.insert(QStringLiteral("groups"), QJsonArray());
    root.insert(QStringLiteral("settings"), QJsonObject());
    const QByteArray original = QJsonDocument(root).toJson();
    writeAll(store.configPath(), original);

    const ConfigStore::LoadResult result = store.load();
    QVERIFY(!result.ok);
    QCOMPARE(static_cast<int>(result.status),
             static_cast<int>(ConfigStore::LoadStatus::RefusedNewerVersion));
    QCOMPARE(readAll(store.configPath()), original);
}

void TestWinTools::configStoreMigratesOlderVersion()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    ConfigStore store(dir.filePath(QStringLiteral("config.json")));

    QJsonObject group;
    group.insert(QStringLiteral("id"), QUuid::createUuid().toString(QUuid::WithoutBraces));
    group.insert(QStringLiteral("name"), QStringLiteral("旧组"));
    group.insert(QStringLiteral("items"), QJsonArray());

    QJsonArray groups;
    groups.append(group);

    QJsonObject root;
    root.insert(QStringLiteral("schemaVersion"), 0);
    root.insert(QStringLiteral("groups"), groups);
    writeAll(store.configPath(), QJsonDocument(root).toJson());

    const ConfigStore::LoadResult result = store.load();
    QVERIFY(result.ok);
    QCOMPARE(static_cast<int>(result.status),
             static_cast<int>(ConfigStore::LoadStatus::Migrated));
    QCOMPARE(result.config.groups.first().name, QStringLiteral("旧组"));
    QCOMPARE(result.config.schemaVersion, 1);

    Config written;
    QVERIFY(loadConfigFile(store.configPath(), &written));
    QCOMPARE(written.schemaVersion, 1);
}

void TestWinTools::configStoreSaveFailure()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString blocker = dir.filePath(QStringLiteral("blocker"));
    writeAll(blocker, QByteArray("x"));

    ConfigStore store(blocker + QStringLiteral("/config.json"));
    QString error;
    QVERIFY(!store.save(Config::makeDefault(), &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(!QFileInfo::exists(blocker + QStringLiteral("/config.json")));
}

void TestWinTools::pathResolverExpandsEnvironment()
{
    FakeEnvironment environment;
    environment.values.insert(QStringLiteral("HOME"), QStringLiteral("C:/Users/tester"));
    FakeFileSystem fileSystem;
    fileSystem.dirs.insert(FakeFileSystem::norm(QStringLiteral("C:/Users/tester/projects")));

    PathResolver resolver(&environment, &fileSystem);
    QCOMPARE(resolver.expand(QStringLiteral("%HOME%/projects")),
             QStringLiteral("C:/Users/tester/projects"));

    Item item = makeItem(ItemType::Directory, QStringLiteral("项目"));
    item.path = QStringLiteral("%HOME%/projects");
    QVERIFY(resolver.classify(item) == PathStatus::Valid);

    item.path = QStringLiteral("%UNKNOWN%/projects");
    QVERIFY(resolver.classify(item) == PathStatus::Missing);
}

void TestWinTools::pathResolverClassifies()
{
    FakeEnvironment environment;
    FakeFileSystem fileSystem;
    fileSystem.dirs.insert(FakeFileSystem::norm(QStringLiteral("C:/Users/tester/projects")));
    fileSystem.files.insert(FakeFileSystem::norm(QStringLiteral("C:/Users/tester/file.txt")));
    fileSystem.files.insert(FakeFileSystem::norm(QStringLiteral("C:/apps/tool.exe")));

    PathResolver resolver(&environment, &fileSystem);

    Item directory = makeItem(ItemType::Directory, QStringLiteral("目录"));
    directory.path = QStringLiteral("C:/Users/tester/projects");
    QVERIFY(resolver.classify(directory) == PathStatus::Valid);

    directory.path = QStringLiteral("C:/Users/tester/file.txt");
    QVERIFY(resolver.classify(directory) == PathStatus::WrongType);

    directory.path = QStringLiteral("C:/missing");
    QVERIFY(resolver.classify(directory) == PathStatus::Missing);

    Item application = makeItem(ItemType::Application, QStringLiteral("应用"));
    application.path = QStringLiteral("C:/apps/tool.exe");
    QVERIFY(resolver.classify(application) == PathStatus::Valid);

    application.path = QStringLiteral("C:/Users/tester/projects");
    QVERIFY(resolver.classify(application) == PathStatus::WrongType);

    Item url = makeItem(ItemType::Url, QStringLiteral("URL"));
    QVERIFY(resolver.classify(url) == PathStatus::Missing);
    url.url = QStringLiteral("https://example.com");
    QVERIFY(resolver.classify(url) == PathStatus::Valid);

    Item command = makeItem(ItemType::Command, QStringLiteral("命令"));
    QVERIFY(resolver.classify(command) == PathStatus::Missing);
    command.command = QStringLiteral("echo hi");
    QVERIFY(resolver.classify(command) == PathStatus::Valid);
    command.workingDir = QStringLiteral("C:/missing-dir");
    QVERIFY(resolver.classify(command) == PathStatus::Missing);
}

void TestWinTools::pathResolverNormalizesCase()
{
    FakeEnvironment environment;
    FakeFileSystem fileSystem;
    PathResolver resolver(&environment, &fileSystem);
    QVERIFY(resolver.samePath(QStringLiteral("C:/Apps/Tool.exe"),
                              QStringLiteral("c:/apps/tool.exe")));
    QVERIFY(!resolver.samePath(QStringLiteral("C:/Apps/A.exe"),
                               QStringLiteral("C:/Apps/B.exe")));
}

void TestWinTools::commandBuilderUsesFlags()
{
    FakeEnvironment environment;
    FakeFileSystem fileSystem;
    PathResolver resolver(&environment, &fileSystem);

    Item item = makeItem(ItemType::Command, QStringLiteral("开发"));
    item.command = QStringLiteral("npm run dev");

    CommandSpec spec = CommandBuilder::build(item, resolver, QStringLiteral("C:/Users/tester"));
    QCOMPARE(spec.program, QStringLiteral("cmd.exe"));
    QCOMPARE(spec.arguments.size(), 2);
    QCOMPARE(spec.arguments.at(0), QStringLiteral("/c"));
    QCOMPARE(spec.arguments.at(1), item.command);
    QCOMPARE(spec.workingDirectory, QStringLiteral("C:/Users/tester"));

    item.keepConsole = true;
    spec = CommandBuilder::build(item, resolver, QStringLiteral("C:/Users/tester"));
    QCOMPARE(spec.arguments.at(0), QStringLiteral("/k"));
}

void TestWinTools::commandBuilderUsesCustomWorkingDirectory()
{
    FakeEnvironment environment;
    environment.values.insert(QStringLiteral("HOME"), QStringLiteral("C:/Users/tester"));
    FakeFileSystem fileSystem;
    PathResolver resolver(&environment, &fileSystem);

    Item item = makeItem(ItemType::Command, QStringLiteral("服务"));
    item.command = QStringLiteral("npm run dev");
    item.workingDir = QStringLiteral("%HOME%/work");

    const CommandSpec spec = CommandBuilder::build(item, resolver, QStringLiteral("C:/home"));
    QCOMPARE(spec.workingDirectory, QStringLiteral("C:/Users/tester/work"));
}

void TestWinTools::browserCatalogDetects()
{
    const QString lmRoot = QStringLiteral("HKEY_LOCAL_MACHINE\\SOFTWARE\\Clients\\StartMenuInternet");
    const QString cuRoot = QStringLiteral("HKEY_CURRENT_USER\\SOFTWARE\\Clients\\StartMenuInternet");

    FakeRegistry registry;
    registry.children.insert(lmRoot, {QStringLiteral("Chrome")});
    registry.children.insert(cuRoot, {QStringLiteral("ChromeCopy")});
    registry.values.insert(lmRoot + QStringLiteral("\\Chrome"), QStringLiteral("Google Chrome"));
    registry.values.insert(lmRoot + QStringLiteral("\\Chrome\\shell\\open\\command"),
                           QStringLiteral("\"C:\\Program Files\\Google\\Chrome\\chrome.exe\" -- \"%1\""));
    registry.values.insert(cuRoot + QStringLiteral("\\ChromeCopy"), QStringLiteral("Chrome Copy"));
    registry.values.insert(cuRoot + QStringLiteral("\\ChromeCopy\\shell\\open\\command"),
                           QStringLiteral("\"C:\\Program Files\\Google\\Chrome\\chrome.exe\""));

    FakeFileSystem fileSystem;
    fileSystem.files.insert(
        FakeFileSystem::norm(QStringLiteral("C:/Program Files/Google/Chrome/chrome.exe")));

    BrowserCatalog catalog(&registry, &fileSystem);
    const QVector<BrowserInfo> browsers = catalog.detect();
    QCOMPARE(browsers.size(), 1);
    QCOMPARE(browsers.first().name, QStringLiteral("Google Chrome"));
    QCOMPARE(browsers.first().executablePath,
             QStringLiteral("C:\\Program Files\\Google\\Chrome\\chrome.exe"));
}

void TestWinTools::browserCatalogExtractsExecutable()
{
    QCOMPARE(BrowserCatalog::extractExecutable(
                 QStringLiteral("\"C:\\Program Files\\Browser\\browser.exe\" -- \"%1\"")),
             QStringLiteral("C:\\Program Files\\Browser\\browser.exe"));
    QCOMPARE(BrowserCatalog::extractExecutable(QStringLiteral("C:\\Tools\\b.exe -x")),
             QStringLiteral("C:\\Tools\\b.exe"));
    QCOMPARE(BrowserCatalog::extractExecutable(QString()), QString());
}

void TestWinTools::launchPlannerDeduplicatesApplications()
{
    FakeEnvironment environment;
    FakeFileSystem fileSystem;
    fileSystem.dirs.insert(FakeFileSystem::norm(QStringLiteral("C:/proj")));
    fileSystem.files.insert(FakeFileSystem::norm(QStringLiteral("C:/apps/run.exe")));
    fileSystem.files.insert(FakeFileSystem::norm(QStringLiteral("C:/apps/other.exe")));
    fileSystem.files.insert(FakeFileSystem::norm(QStringLiteral("C:/docs/a.txt")));
    PathResolver resolver(&environment, &fileSystem);

    FakeEnumerator enumerator;
    enumerator.paths << QStringLiteral("C:/APPS/RUN.EXE");

    LaunchPlanner planner(&resolver, &enumerator, QStringLiteral("C:/Users/tester"));

    Group group;
    Item directory = makeItem(ItemType::Directory, QStringLiteral("目录"));
    directory.path = QStringLiteral("C:/proj");
    Item runningApp = makeItem(ItemType::Application, QStringLiteral("已运行"));
    runningApp.path = QStringLiteral("C:/apps/run.exe");
    Item otherApp = makeItem(ItemType::Application, QStringLiteral("未运行"));
    otherApp.path = QStringLiteral("C:/apps/other.exe");
    Item url = makeItem(ItemType::Url, QStringLiteral("网址"));
    url.url = QStringLiteral("https://example.com");
    Item file = makeItem(ItemType::File, QStringLiteral("文件"));
    file.path = QStringLiteral("C:/docs/a.txt");
    Item missing = makeItem(ItemType::File, QStringLiteral("缺失"));
    missing.path = QStringLiteral("C:/missing.txt");
    Item command = makeItem(ItemType::Command, QStringLiteral("命令"));
    command.command = QStringLiteral("echo hi");

    group.items << directory << runningApp << otherApp << url << file << missing << command;

    const LaunchPlan plan = planner.plan(group, false);
    QCOMPARE(plan.items.size(), 7);
    QVERIFY(plan.items.at(0).status == LaunchStatus::Success);
    QVERIFY(plan.items.at(1).status == LaunchStatus::Skipped);
    QVERIFY(plan.items.at(2).status == LaunchStatus::Success);
    QVERIFY(plan.items.at(3).status == LaunchStatus::Success);
    QVERIFY(plan.items.at(4).status == LaunchStatus::Success);
    QVERIFY(plan.items.at(5).status == LaunchStatus::Invalid);
    QVERIFY(plan.items.at(6).status == LaunchStatus::Success);
    QVERIFY(!plan.items.at(5).message.isEmpty());
}

void TestWinTools::launchPlannerForceRelaunch()
{
    FakeEnvironment environment;
    FakeFileSystem fileSystem;
    fileSystem.files.insert(FakeFileSystem::norm(QStringLiteral("C:/apps/run.exe")));
    PathResolver resolver(&environment, &fileSystem);

    FakeEnumerator enumerator;
    enumerator.paths << QStringLiteral("C:/apps/run.exe");
    LaunchPlanner planner(&resolver, &enumerator, QStringLiteral("C:/Users/tester"));

    Item application = makeItem(ItemType::Application, QStringLiteral("应用"));
    application.path = QStringLiteral("C:/apps/run.exe");

    const LaunchPlan plan = planner.plan(application, true);
    QCOMPARE(plan.items.size(), 1);
    QVERIFY(plan.items.first().status == LaunchStatus::Success);
    QVERIFY(plan.items.first().action.kind == LaunchAction::Kind::StartProcess);
    QCOMPARE(plan.items.first().action.program, QStringLiteral("C:/apps/run.exe"));
}

void TestWinTools::launchPlannerCommandAction()
{
    FakeEnvironment environment;
    FakeFileSystem fileSystem;
    PathResolver resolver(&environment, &fileSystem);
    LaunchPlanner planner(&resolver, nullptr, QStringLiteral("C:/Users/tester"));

    Item command = makeItem(ItemType::Command, QStringLiteral("命令"));
    command.command = QStringLiteral("npm run dev");

    const LaunchPlan plan = planner.plan(command, false);
    QCOMPARE(plan.items.size(), 1);
    const PlannedItem &planned = plan.items.first();
    QVERIFY(planned.status == LaunchStatus::Success);
    QVERIFY(planned.action.kind == LaunchAction::Kind::StartProcess);
    QCOMPARE(planned.action.program, QStringLiteral("cmd.exe"));
    QCOMPARE(planned.action.arguments.size(), 2);
    QCOMPARE(planned.action.arguments.at(0), QStringLiteral("/c"));
    QCOMPARE(planned.action.arguments.at(1), QStringLiteral("npm run dev"));
    QCOMPARE(planned.action.workingDirectory, QStringLiteral("C:/Users/tester"));
}

void TestWinTools::loggerWritesDatedFile()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    FakeClock clock;
    clock.value = QDateTime(QDate(2026, 11, 13), QTime(10, 0, 0));

    Logger logger(dir.path(), &clock);
    logger.log(QStringLiteral("hello"));

    const QString path = logger.logPathFor(clock.value);
    QVERIFY(QFileInfo::exists(path));
    QCOMPARE(QFileInfo(path).fileName(), QStringLiteral("2026-11-13.log"));
    const QString content = QString::fromUtf8(readAll(path));
    QVERIFY(content.contains(QStringLiteral("[2026-11-13 10:00:00]")));
    QVERIFY(content.contains(QStringLiteral("hello")));
}

void TestWinTools::loggerPrunesOldFiles()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QDate start(2020, 1, 1);
    for (int i = 0; i < 35; ++i) {
        const QDateTime time(start.addDays(i), QTime(0, 0, 0));
        QFile file(QDir(dir.path()).filePath(Logger::logFileNameFor(time)));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("x");
        file.close();
    }

    FakeClock clock;
    clock.value = QDateTime::currentDateTime();
    Logger logger(dir.path(), &clock);
    logger.pruneOldLogs(30);

    const QStringList remaining = QDir(dir.path()).entryList({QStringLiteral("*.log")}, QDir::Files);
    QCOMPARE(remaining.size(), 30);
    QVERIFY(!remaining.contains(QStringLiteral("2020-01-01.log")));
    QVERIFY(!remaining.contains(QStringLiteral("2020-01-05.log")));
    QVERIFY(remaining.contains(QStringLiteral("2020-01-06.log")));
}

QTEST_GUILESS_MAIN(TestWinTools)
#include "tst_wintools.moc"
