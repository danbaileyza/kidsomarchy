#pragma once

#include <QByteArray>
#include <QString>
#include <QStringList>

// Files of one Workshop project, kept inside ~/Workshop/<project>.
//
// Everything is opened relative to the project folder with openat2 and
// RESOLVE_BENEATH | RESOLVE_NO_SYMLINKS, so no path the model (or anything
// else) supplies can reach outside the folder: not with "..", not with an
// absolute path, and not through a symlink anywhere along the way, even one
// created after the path was checked. Paths are also checked as text first,
// so errors are friendly and names stay simple.
class ProjectFiles {
public:
    static constexpr qsizetype maxFileBytes = 512 * 1024;
    static constexpr int maxFiles = 200;
    static constexpr int maxDepth = 4;

    // `root` is the Workshop folder (usually ~/Workshop); `project` a name
    // like "cat-game". The folders are created if missing.
    ProjectFiles(const QString &root, const QString &project);
    ~ProjectFiles();
    ProjectFiles(const ProjectFiles &) = delete;
    ProjectFiles &operator=(const ProjectFiles &) = delete;

    bool isOpen() const { return m_dir >= 0; }
    QString error() const { return m_error; }

    static bool validProject(const QString &name);
    // A relative path of simple names: letters, digits, '.', '_' and '-',
    // nothing hidden, no "." or "..", at most maxDepth folders deep.
    static bool validPath(const QString &path, QString *why = nullptr);

    bool write(const QString &path, const QByteArray &content, QString *error);
    bool read(const QString &path, qsizetype maxBytes, QByteArray *out, QString *error) const;
    // Regular files under the project, as relative paths with sizes.
    QStringList list(QString *error) const;

    static QString mimeType(const QString &path);

private:
    int openBeneath(int dirfd, const QString &path, int flags, int mode = 0) const;
    int openParent(const QString &path, bool create, QString *leaf, QString *error) const;
    int countFiles(int dirfd, int depth) const;
    void walk(int dirfd, const QString &prefix, int depth, QStringList &out) const;

    int m_dir = -1;
    QString m_error;
};
