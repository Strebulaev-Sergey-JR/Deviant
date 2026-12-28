// A thin JNI wrapper over libarchive for app.gamedeck.local.NativeArchive. It opens volumes by their
// file descriptors, walks the entries and reads their data. It knows nothing of paths: every rule
// about names is in SafePaths.kt. Nothing here calls back into Java.
//
// The descriptors stay the caller's: they are read with pread, never moved and never closed.

#include <jni.h>

#include <locale.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include <archive.h>
#include <archive_entry.h>

namespace {

constexpr size_t BLOCK = 256 * 1024;

struct Volume {
    int fd;
    int64_t size;
    int64_t position;
    std::vector<char> buffer;
};

struct Handle {
    struct archive *archive = nullptr;
    struct archive_entry *entry = nullptr;
    std::vector<Volume> volumes;
    std::vector<char> data;
    std::string error;
};

// libarchive converts names to the charset of the thread's locale, and only UTF-8 holds them all.
class Utf8Locale {
public:
    Utf8Locale() : locale(newlocale(LC_CTYPE_MASK, "C.UTF-8", static_cast<locale_t>(0))) {
        if (locale) previous = uselocale(locale);
    }
    ~Utf8Locale() {
        if (!locale) return;
        uselocale(previous);
        freelocale(locale);
    }
    Utf8Locale(const Utf8Locale &) = delete;
    Utf8Locale &operator=(const Utf8Locale &) = delete;

private:
    locale_t locale;
    locale_t previous = static_cast<locale_t>(0);
};

la_ssize_t readVolume(struct archive *archive, void *data, const void **buffer) {
    Volume *volume = static_cast<Volume *>(data);
    ssize_t count;
    do {
        count = pread(volume->fd, volume->buffer.data(), volume->buffer.size(), volume->position);
    } while (count < 0 && errno == EINTR);
    if (count < 0) {
        archive_set_error(archive, errno, "Read failed");
        return -1;
    }
    volume->position += count;
    *buffer = volume->buffer.data();
    return count;
}

la_int64_t skipVolume(struct archive *, void *data, la_int64_t request) {
    Volume *volume = static_cast<Volume *>(data);
    int64_t left = std::max<int64_t>(volume->size - volume->position, 0);
    int64_t skipped = std::min<int64_t>(request, left);
    volume->position += skipped;
    return skipped;
}

la_int64_t seekVolume(struct archive *, void *data, la_int64_t offset, int whence) {
    Volume *volume = static_cast<Volume *>(data);
    int64_t base = whence == SEEK_CUR ? volume->position : whence == SEEK_END ? volume->size : 0;
    if (base + offset < 0) return ARCHIVE_FATAL;
    volume->position = base + offset;
    return volume->position;
}

// The next volume is read from its start.
int switchVolume(struct archive *, void *, void *next) {
    static_cast<Volume *>(next)->position = 0;
    return ARCHIVE_OK;
}

int openVolume(struct archive *, void *data) {
    static_cast<Volume *>(data)->position = 0;
    return ARCHIVE_OK;
}

int closeVolume(struct archive *, void *) {
    return ARCHIVE_OK;
}

void remember(Handle *handle) {
    const char *message = archive_error_string(handle->archive);
    handle->error = message ? message : "Unknown error";
}

Handle *from(jlong handle) {
    return reinterpret_cast<Handle *>(static_cast<intptr_t>(handle));
}

bool openArchive(Handle *handle, const std::vector<jint> &descriptors) {
    if (descriptors.empty()) {
        handle->error = "No volumes";
        return false;
    }
    // The callbacks keep pointers to the volumes: the vector must not grow after this.
    handle->volumes.reserve(descriptors.size());
    for (jint fd : descriptors) {
        struct stat status;
        if (fstat(fd, &status) != 0 || !S_ISREG(status.st_mode)) {
            handle->error = "Not a file that can be read at any place";
            return false;
        }
        handle->volumes.push_back(Volume{fd, static_cast<int64_t>(status.st_size), 0, std::vector<char>(BLOCK)});
    }
    struct archive *archive = handle->archive;
    archive_read_support_format_zip(archive);
    archive_read_support_format_7zip(archive);
    archive_read_support_format_rar(archive);
    archive_read_support_format_rar5(archive);
    archive_read_set_open_callback(archive, openVolume);
    archive_read_set_read_callback(archive, readVolume);
    archive_read_set_skip_callback(archive, skipVolume);
    archive_read_set_seek_callback(archive, seekVolume);
    archive_read_set_switch_callback(archive, switchVolume);
    archive_read_set_close_callback(archive, closeVolume);
    for (Volume &volume : handle->volumes) {
        if (archive_read_append_callback_data(archive, &volume) != ARCHIVE_OK) {
            remember(handle);
            return false;
        }
    }
    if (archive_read_open1(archive) != ARCHIVE_OK) {
        remember(handle);
        return false;
    }
    return true;
}

}  // namespace

#define NATIVE(type, name) extern "C" JNIEXPORT type JNICALL Java_app_gamedeck_local_NativeArchive_##name

// 0 when there is no memory; otherwise a handle that close() must get, whether open() works or not.
NATIVE(jlong, create)(JNIEnv *, jobject) {
    Handle *handle = new Handle;
    handle->archive = archive_read_new();
    if (!handle->archive) {
        delete handle;
        return 0;
    }
    return static_cast<jlong>(reinterpret_cast<intptr_t>(handle));
}

NATIVE(jboolean, open)(JNIEnv *env, jobject, jlong pointer, jintArray fds) {
    Utf8Locale locale;
    std::vector<jint> descriptors(static_cast<size_t>(env->GetArrayLength(fds)));
    env->GetIntArrayRegion(fds, 0, static_cast<jsize>(descriptors.size()), descriptors.data());
    return openArchive(from(pointer), descriptors) ? JNI_TRUE : JNI_FALSE;
}

// 1: an entry, 0: the end, -1: an error.
NATIVE(jint, next)(JNIEnv *, jobject, jlong pointer) {
    Utf8Locale locale;
    Handle *handle = from(pointer);
    handle->entry = nullptr;
    int result = archive_read_next_header(handle->archive, &handle->entry);
    if (result == ARCHIVE_EOF) return 0;
    // A warning still gives the entry; sizes and checksums are verified while its data is read.
    if ((result == ARCHIVE_OK || result == ARCHIVE_WARN) && archive_entry_pathname(handle->entry)) return 1;
    remember(handle);
    return -1;
}

// The bytes of the name as libarchive has them: UTF-8, or the zip's own bytes when it did not say.
NATIVE(jbyteArray, name)(JNIEnv *env, jobject, jlong pointer) {
    Utf8Locale locale;
    Handle *handle = from(pointer);
    const char *name = handle->entry ? archive_entry_pathname(handle->entry) : nullptr;
    std::string text = name ? name : "";
    jbyteArray bytes = env->NewByteArray(static_cast<jsize>(text.size()));
    if (bytes) {
        env->SetByteArrayRegion(bytes, 0, static_cast<jsize>(text.size()),
                                reinterpret_cast<const jbyte *>(text.data()));
    }
    return bytes;
}

// -1 when the archive does not say.
NATIVE(jlong, size)(JNIEnv *, jobject, jlong pointer) {
    Handle *handle = from(pointer);
    if (!handle->entry || !archive_entry_size_is_set(handle->entry)) return -1;
    return static_cast<jlong>(archive_entry_size(handle->entry));
}

// The numbers are those of NativeArchive: file, folder, symbolic link, hard link, anything else.
NATIVE(jint, type)(JNIEnv *, jobject, jlong pointer) {
    Utf8Locale locale;
    Handle *handle = from(pointer);
    if (!handle->entry) return 4;
    if (archive_entry_hardlink(handle->entry)) return 3;
    switch (archive_entry_filetype(handle->entry)) {
        case AE_IFREG: return 0;
        case AE_IFDIR: return 1;
        case AE_IFLNK: return 2;
        default: return 4;
    }
}

// Whether the entry, or after a failed next() the archive, is behind a password.
NATIVE(jboolean, encrypted)(JNIEnv *, jobject, jlong pointer) {
    Handle *handle = from(pointer);
    if (handle->entry && archive_entry_is_encrypted(handle->entry)) return JNI_TRUE;
    if (!handle->error.empty() && archive_read_has_encrypted_entries(handle->archive) > 0) return JNI_TRUE;
    return JNI_FALSE;
}

// The count of bytes put at the start of the array, 0 at the end of the entry, -1 on an error.
NATIVE(jint, read)(JNIEnv *env, jobject, jlong pointer, jbyteArray buffer) {
    Utf8Locale locale;
    Handle *handle = from(pointer);
    handle->data.resize(static_cast<size_t>(env->GetArrayLength(buffer)));
    la_ssize_t count = archive_read_data(handle->archive, handle->data.data(), handle->data.size());
    if (count < 0) {
        remember(handle);
        return -1;
    }
    env->SetByteArrayRegion(buffer, 0, static_cast<jsize>(count),
                            reinterpret_cast<const jbyte *>(handle->data.data()));
    return static_cast<jint>(count);
}

// libarchive's words for the last failure: plain ASCII without names of the player's files.
NATIVE(jstring, error)(JNIEnv *env, jobject, jlong pointer) {
    std::string text = from(pointer)->error;
    for (char &c : text) {
        if (static_cast<unsigned char>(c) < 0x20 || static_cast<unsigned char>(c) > 0x7e) c = '?';
    }
    return env->NewStringUTF(text.c_str());
}

NATIVE(void, close)(JNIEnv *, jobject, jlong pointer) {
    Utf8Locale locale;
    Handle *handle = from(pointer);
    archive_read_free(handle->archive);
    delete handle;
}
