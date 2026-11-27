// Workshop's file tools must never reach outside ~/Workshop/<project>.

#include "projectfiles.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

class FilesTests : public QObject {
    Q_OBJECT

    static QByteArray slurp(const QString &path) {
        QFile f(path);
        return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray("<missing>");
    }

private slots:
    void roundTrip() {
        QTemporaryDir tmp;
        ProjectFiles files(tmp.filePath("Workshop"), "cat-game");
        QVERIFY2(files.isOpen(), qPrintable(files.error()));
        QString error;
        QVERIFY2(files.write("index.html", "<p>hi</p>", &error), qPrintable(error));
        QVERIFY2(files.write("sprites/cat.svg", "<svg/>", &error), qPrintable(error));
        QByteArray data;
        QVERIFY(files.read("sprites/cat.svg", 1000, &data, &error));
        QCOMPARE(data, QByteArray("<svg/>"));
        QCOMPARE(files.list(&error), (QStringList{"index.html (9 bytes)", "sprites/cat.svg (6 bytes)"}));
        QCOMPARE(slurp(tmp.filePath("Workshop/cat-game/index.html")), QByteArray("<p>hi</p>"));
    }

    void badPathsRefused() {
        for (const auto &p : {"../x.html", "/etc/passwd", "a/../../x", ".hidden", "a/./b", "", "a b.html",
                              "a/b/c/d/e/f.html", "x\ny", "con:x"})
            QVERIFY2(!ProjectFiles::validPath(p), p);
        QVERIFY(ProjectFiles::validPath("game/levels/one.json"));
        QVERIFY(!ProjectFiles::validProject("../evil"));
        QVERIFY(!ProjectFiles::validProject("cat\n"));
    }

    void symlinkInsideProjectIsNotFollowed() {
        QTemporaryDir tmp;
        QDir().mkpath(tmp.filePath("outside"));
        QFile secret(tmp.filePath("outside/secret.txt"));
        QVERIFY(secret.open(QIODevice::WriteOnly));
        secret.write("secret");
        secret.close();
        ProjectFiles files(tmp.filePath("Workshop"), "p");
        QVERIFY(files.isOpen());
        // A folder link and a file link, both pointing outside.
        QVERIFY(QFile::link(tmp.filePath("outside"), tmp.filePath("Workshop/p/escape")));
        QVERIFY(QFile::link(tmp.filePath("outside/secret.txt"), tmp.filePath("Workshop/p/secret.txt")));
        QString error;
        QByteArray data;
        QVERIFY(!files.write("escape/new.html", "x", &error));
        QVERIFY(!QFile::exists(tmp.filePath("outside/new.html")));
        QVERIFY(!files.read("escape/secret.txt", 1000, &data, &error));
        QVERIFY(!files.read("secret.txt", 1000, &data, &error));
        // Writing over the link must not write through it.
        QVERIFY(!files.write("secret.txt", "overwritten", &error));
        QCOMPARE(slurp(tmp.filePath("outside/secret.txt")), QByteArray("secret"));
        // Links don't show in the listing.
        QVERIFY(files.list(&error).isEmpty());
    }

    void symlinkedProjectOrRootRefused() {
        QTemporaryDir tmp;
        QDir().mkpath(tmp.filePath("outside"));
        QDir().mkpath(tmp.filePath("Workshop"));
        QVERIFY(QFile::link(tmp.filePath("outside"), tmp.filePath("Workshop/linked")));
        ProjectFiles project(tmp.filePath("Workshop"), "linked");
        QVERIFY(!project.isOpen());
        QVERIFY(QFile::link(tmp.filePath("outside"), tmp.filePath("LinkedRoot")));
        ProjectFiles root(tmp.filePath("LinkedRoot"), "p");
        QVERIFY(!root.isOpen());
        QVERIFY(!QFile::exists(tmp.filePath("outside/p")));
    }

    void limits() {
        QTemporaryDir tmp;
        ProjectFiles files(tmp.filePath("Workshop"), "p");
        QString error;
        QVERIFY(!files.write("big.html", QByteArray(ProjectFiles::maxFileBytes + 1, 'x'), &error));
        QVERIFY(files.write("ok.html", QByteArray(ProjectFiles::maxFileBytes, 'x'), &error));
        QByteArray data;
        QVERIFY(!files.read("ok.html", 1000, &data, &error));
        for (int i = 1; i < ProjectFiles::maxFiles; ++i)
            QVERIFY(files.write(QStringLiteral("f%1.txt").arg(i), "x", &error));
        QVERIFY(!files.write("one-too-many.txt", "x", &error));
        QVERIFY(files.write("f1.txt", "replacing is fine", &error));
    }
};

QTEST_GUILESS_MAIN(FilesTests)
#include "tst_files.moc"
