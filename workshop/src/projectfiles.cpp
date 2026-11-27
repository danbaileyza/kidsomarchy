#include "projectfiles.h"

#include <QFileInfo>
#include <QRandomGenerator>
#include <QRegularExpression>

#include <cerrno>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {

constexpr unsigned long long kResolve = RESOLVE_BENEATH | RESOLVE_NO_SYMLINKS | RESOLVE_NO_MAGICLINKS;

QString errnoText() {
    return QString::fromLocal8Bit(strerror(errno));
}

} // namespace

bool ProjectFiles::validProject(const QString &name) {
    static const QRegularExpression pattern(QStringLiteral("\\A[a-z0-9][a-z0-9-]{0,39}\\z"));
    return pattern.match(name).hasMatch();
}

bool ProjectFiles::validPath(const QString &path, QString *why) {
    auto no = [why](const QString &reason) {
        if (why) *why = reason;
        return false;
    };
    if (path.isEmpty() || path.size() > 200) return no("a file name must be 1 to 200 characters");
    if (path.startsWith('/')) return no("use a path inside the project, like index.html");
    static const QRegularExpression part(QStringLiteral("\\A[A-Za-z0-9_-][A-Za-z0-9._-]{0,63}\\z"));
    const auto parts = path.split('/');
    if (parts.size() > maxDepth + 1) return no(QStringLiteral("folders can be at most %1 deep").arg(maxDepth));
    for (const auto &p : parts) {
        if (p == "." || p == "..") return no("'..' and '.' aren't allowed in paths");
        if (!part.match(p).hasMatch()) return no(QStringLiteral("'%1' isn't a simple file or folder name").arg(p));
    }
    return true;
}

ProjectFiles::ProjectFiles(const QString &root, const QString &project) {
    if (!validProject(project)) {
        m_error = QStringLiteral("'%1' isn't a valid project name").arg(project);
        return;
    }
    // The Workshop folder itself must be a real folder, not a symlink.
    const auto rootBytes = root.toLocal8Bit();
    ::mkdir(rootBytes.constData(), 0755);
    const int rootFd = ::open(rootBytes.constData(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (rootFd < 0) {
        m_error = QStringLiteral("can't open %1: %2").arg(root, errnoText());
        return;
    }
    const auto name = project.toLocal8Bit();
    ::mkdirat(rootFd, name.constData(), 0755);
    m_dir = openBeneath(rootFd, project, O_RDONLY | O_DIRECTORY);
    if (m_dir < 0) m_error = QStringLiteral("can't open project %1: %2").arg(project, errnoText());
    ::close(rootFd);
}

ProjectFiles::~ProjectFiles() {
    if (m_dir >= 0) ::close(m_dir);
}

int ProjectFiles::openBeneath(int dirfd, const QString &path, int flags, int mode) const {
    struct open_how how {};
    how.flags = static_cast<unsigned long long>(flags | O_CLOEXEC | O_NOFOLLOW);
    how.mode = static_cast<unsigned long long>((flags & O_CREAT) ? mode : 0);
    how.resolve = kResolve;
    const auto bytes = path.toLocal8Bit();
    int fd;
    do fd = ::openat2(dirfd, bytes.constData(), &how, sizeof(how));
    while (fd < 0 && errno == EAGAIN);
    return fd;
}

// Opens (creating, if asked) every folder in `path` except the last part,
// one component at a time, and returns the innermost folder.
int ProjectFiles::openParent(const QString &path, bool create, QString *leaf, QString *error) const {
    auto parts = path.split('/');
    *leaf = parts.takeLast();
    int fd = ::dup(m_dir);
    for (const auto &part : parts) {
        if (create) ::mkdirat(fd, part.toLocal8Bit().constData(), 0755);
        const int next = openBeneath(fd, part, O_RDONLY | O_DIRECTORY);
        ::close(fd);
        if (next < 0) {
            if (error) *error = QStringLiteral("can't open folder '%1': %2").arg(part, errnoText());
            return -1;
        }
        fd = next;
    }
    return fd;
}

int ProjectFiles::countFiles(int dirfd, int depth) const {
    if (depth > maxDepth) return 0;
    const int fd = ::dup(dirfd);
    DIR *dir = ::fdopendir(fd);
    if (!dir) {
        ::close(fd);
        return 0;
    }
    ::rewinddir(dir);
    int count = 0;
    while (const dirent *e = ::readdir(dir)) {
        if (e->d_name[0] == '.') continue;
        struct stat st {};
        if (::fstatat(::dirfd(dir), e->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0) continue;
        if (S_ISREG(st.st_mode)) ++count;
        else if (S_ISDIR(st.st_mode)) {
            const int sub = openBeneath(::dirfd(dir), QString::fromLocal8Bit(e->d_name), O_RDONLY | O_DIRECTORY);
            if (sub >= 0) {
                count += countFiles(sub, depth + 1);
                ::close(sub);
            }
        }
    }
    ::closedir(dir);
    return count;
}

bool ProjectFiles::write(const QString &path, const QByteArray &content, QString *error) {
    if (!isOpen()) return (*error = m_error, false);
    QString why;
    if (!validPath(path, &why)) return (*error = why, false);
    if (content.size() > maxFileBytes)
        return (*error = QStringLiteral("files can be at most %1 KB").arg(maxFileBytes / 1024), false);

    QString leaf;
    const int dir = openParent(path, true, &leaf, error);
    if (dir < 0) return false;

    struct stat existing {};
    const bool exists = ::fstatat(dir, leaf.toLocal8Bit().constData(), &existing, AT_SYMLINK_NOFOLLOW) == 0;
    if (exists && !S_ISREG(existing.st_mode)) {
        ::close(dir);
        return (*error = QStringLiteral("'%1' exists and isn't a plain file").arg(path), false);
    }
    if (!exists && countFiles(m_dir, 0) >= maxFiles) {
        ::close(dir);
        return (*error = QStringLiteral("a project can have at most %1 files").arg(maxFiles), false);
    }

    // Write beside the target, then rename over it, so a half-written file
    // never shows in the preview. renameat replaces a symlink at the target
    // rather than following it.
    const auto tmp = QStringLiteral(".tmp-%1").arg(QRandomGenerator::global()->generate(), 8, 16, QChar('0'));
    const int fd = openBeneath(dir, tmp, O_WRONLY | O_CREAT | O_EXCL, 0644);
    if (fd < 0) {
        ::close(dir);
        return (*error = QStringLiteral("can't write '%1': %2").arg(path, errnoText()), false);
    }
    const bool ok = ::write(fd, content.constData(), size_t(content.size())) == content.size();
    ::close(fd);
    const auto tmpBytes = tmp.toLocal8Bit();
    if (!ok || ::renameat(dir, tmpBytes.constData(), dir, leaf.toLocal8Bit().constData()) != 0) {
        *error = QStringLiteral("can't save '%1': %2").arg(path, errnoText());
        ::unlinkat(dir, tmpBytes.constData(), 0);
        ::close(dir);
        return false;
    }
    ::close(dir);
    return true;
}

bool ProjectFiles::read(const QString &path, qsizetype maxBytes, QByteArray *out, QString *error) const {
    if (!isOpen()) return (*error = m_error, false);
    QString why;
    if (!validPath(path, &why)) return (*error = why, false);
    const int fd = openBeneath(m_dir, path, O_RDONLY);
    if (fd < 0) return (*error = QStringLiteral("there's no file '%1'").arg(path), false);
    struct stat st {};
    if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        ::close(fd);
        return (*error = QStringLiteral("'%1' isn't a plain file").arg(path), false);
    }
    if (st.st_size > maxBytes) {
        ::close(fd);
        return (*error = QStringLiteral("'%1' is too big to read here (%2 KB)").arg(path).arg(st.st_size / 1024), false);
    }
    out->resize(qsizetype(st.st_size));
    qsizetype done = 0;
    while (done < out->size()) {
        const auto n = ::read(fd, out->data() + done, size_t(out->size() - done));
        if (n <= 0) break;
        done += n;
    }
    out->resize(done);
    ::close(fd);
    return true;
}

void ProjectFiles::walk(int dirfd, const QString &prefix, int depth, QStringList &out) const {
    if (depth > maxDepth || out.size() >= maxFiles) return;
    const int fd = ::dup(dirfd);
    DIR *dir = ::fdopendir(fd);
    if (!dir) {
        ::close(fd);
        return;
    }
    ::rewinddir(dir);
    QStringList names;
    while (const dirent *e = ::readdir(dir)) {
        if (e->d_name[0] != '.') names << QString::fromLocal8Bit(e->d_name);
    }
    names.sort();
    for (const auto &name : names) {
        struct stat st {};
        if (::fstatat(::dirfd(dir), name.toLocal8Bit().constData(), &st, AT_SYMLINK_NOFOLLOW) != 0) continue;
        if (S_ISREG(st.st_mode)) {
            out << QStringLiteral("%1%2 (%3 bytes)").arg(prefix, name).arg(st.st_size);
        } else if (S_ISDIR(st.st_mode)) {
            const int sub = openBeneath(::dirfd(dir), name, O_RDONLY | O_DIRECTORY);
            if (sub >= 0) {
                walk(sub, prefix + name + "/", depth + 1, out);
                ::close(sub);
            }
        }
        // Symlinks and anything else are left out.
    }
    ::closedir(dir);
}

QStringList ProjectFiles::list(QString *error) const {
    if (!isOpen()) {
        if (error) *error = m_error;
        return {};
    }
    QStringList out;
    walk(m_dir, {}, 0, out);
    return out;
}

QString ProjectFiles::mimeType(const QString &path) {
    const auto suffix = QFileInfo(path).suffix().toLower();
    static const QHash<QString, QString> types{
        // Text is UTF-8: the model writes UTF-8, and emoji are common.
        {"html", "text/html; charset=utf-8"}, {"htm", "text/html; charset=utf-8"},
        {"css", "text/css; charset=utf-8"}, {"js", "text/javascript; charset=utf-8"},
        {"mjs", "text/javascript; charset=utf-8"}, {"json", "application/json; charset=utf-8"},
        {"svg", "image/svg+xml"},
        {"png", "image/png"}, {"jpg", "image/jpeg"}, {"jpeg", "image/jpeg"}, {"gif", "image/gif"},
        {"webp", "image/webp"}, {"txt", "text/plain; charset=utf-8"}, {"md", "text/plain; charset=utf-8"},
        {"wav", "audio/wav"}, {"mp3", "audio/mpeg"}, {"ogg", "audio/ogg"},
    };
    return types.value(suffix, "application/octet-stream");
}
