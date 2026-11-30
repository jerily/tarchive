/*
 * Copyright Jerily LTD. All Rights Reserved.
 * SPDX-FileCopyrightText: 2024 Neofytos Dimitriou (neo@jerily.cy)
 * SPDX-FileCopyrightText: 2026 Jerily LTD
 * SPDX-License-Identifier: MIT
 */
#include <archive.h>
#include <archive_entry.h>
#include <tcl.h>
#include <string.h>

#ifndef PACKAGE_VERSION
#define PACKAGE_VERSION "0.1.0"
#endif
#if TCL_MAJOR_VERSION >= 9
typedef Tcl_Size Count;
#else
typedef int Count;
#endif

typedef struct {
    Tcl_Interp *interp;
    Tcl_Obj *filename, *directory, *onentry, *onwarning;
    int strip, keep;
    struct archive *reader, *disk;
    Tcl_DString base;
} Request;

static int fail(Tcl_Interp *interp, const char *kind, Tcl_Obj *message)
{
    Tcl_SetObjResult(interp, message);
    Tcl_SetErrorCode(interp, "TARCHIVE", kind, NULL);
    return TCL_ERROR;
}

static const char *detail(struct archive *archive)
{
    const char *message = archive_error_string(archive);
    return message ? message : "archive operation failed";
}

/* libarchive uses the native byte representation for pathnames. */
static Tcl_Obj *text_obj(const char *text)
{
    Tcl_DString value;
    Tcl_ExternalToUtfDString(NULL, text, -1, &value);
    Tcl_Obj *result = Tcl_NewStringObj(Tcl_DStringValue(&value), Tcl_DStringLength(&value));
    Tcl_DStringFree(&value);
    return result;
}

static int native_path(Tcl_Interp *interp, Tcl_Obj *path, int absolute, Tcl_DString *out)
{
    Tcl_Obj *normalized = Tcl_FSGetNormalizedPath(interp, path);
    if (!normalized) return TCL_ERROR;
    if (!Tcl_FSGetNativePath(normalized)) {
        return fail(interp, "PATH", Tcl_NewStringObj("expected a native filesystem path", -1));
    }
    Count size;
    Tcl_Obj *name = absolute || Tcl_GetPathType(Tcl_GetString(path)) != TCL_PATH_RELATIVE ? normalized : path;
    const char *text = Tcl_GetStringFromObj(name, &size);
    Tcl_UtfToExternalDString(NULL, text, size, out);
    if (memchr(Tcl_DStringValue(out), 0, (size_t)Tcl_DStringLength(out)) != NULL) {
        return fail(interp, "PATH", Tcl_NewStringObj("unexpected NUL in path", -1));
    }
    return TCL_OK;
}

static int notify(Request *req, Tcl_Obj *prefix, Tcl_Obj *a, Tcl_Obj *b)
{
    Tcl_Obj *command = Tcl_DuplicateObj(prefix);
    Tcl_IncrRefCount(command);
    Tcl_ListObjAppendElement(NULL, command, a);
    Tcl_ListObjAppendElement(NULL, command, b);
    int rc = Tcl_EvalObjEx(req->interp, command, TCL_EVAL_GLOBAL);
    Tcl_DecrRefCount(command);
    if (rc == TCL_OK) Tcl_ResetResult(req->interp);
    return rc;
}

static int warning(Request *req, const char *where, struct archive *archive)
{
    if (!req->onwarning) return TCL_OK;
    return notify(req, req->onwarning, Tcl_NewStringObj(where, -1), text_obj(detail(archive)));
}

static int read_open(Request *req)
{
    Tcl_DString file;
    Tcl_DStringInit(&file);
    int rc = native_path(req->interp, req->filename, 0, &file);
    if (rc == TCL_OK) {
        req->reader = archive_read_new();
        if (!req->reader) {
            rc = fail(req->interp, "READ", Tcl_NewStringObj("unable to allocate archive reader", -1));
        } else {
            archive_read_support_filter_all(req->reader);
            archive_read_support_format_all(req->reader);
            if (archive_read_open_filename(req->reader, Tcl_DStringValue(&file), 10240) != ARCHIVE_OK) {
                rc = fail(req->interp, "READ", Tcl_ObjPrintf("unable to open archive \"%s\": %s",
                          Tcl_GetString(req->filename), detail(req->reader)));
            }
        }
    }
    Tcl_DStringFree(&file);
    return rc;
}

static int next_header(Request *req, struct archive_entry **entry, int *done)
{
    int rc = archive_read_next_header(req->reader, entry);
    *done = rc == ARCHIVE_EOF;
    if (rc == ARCHIVE_OK || *done) return TCL_OK;
    if (rc == ARCHIVE_WARN && *entry) return warning(req, "reader", req->reader);
    return fail(req->interp, "READ", Tcl_ObjPrintf("unable to read the archive \"%s\": %s",
                Tcl_GetString(req->filename), detail(req->reader)));
}

/* Split on archive separators. Reconstruct relative names literally, including
 * a leading tilde. An unsafe component cannot become safe by being stripped. */
static int relative_name(Request *req, const char *name, int directory, Tcl_DString *relative)
{
    if (!name || !*name || *name == '/') goto unsafe;
#ifdef _WIN32
    if (strchr(name, '\\') || strchr(name, ':')) goto unsafe;
#endif
    size_t count = 0;
    const char *first = NULL;
    size_t first_size = 0;
    for (const char *p = name; *p;) {
        size_t size = strcspn(p, "/");
        if (size == 2 && p[0] == '.' && p[1] == '.') goto unsafe;
        if (size) {
            if (!count) {first = p; first_size = size;}
            ++count;
            if (count > (size_t)req->strip && !(size == 1 && p[0] == '.')) {
                if (Tcl_DStringLength(relative)) Tcl_DStringAppend(relative, "/", 1);
                Tcl_DStringAppend(relative, p, (Count)size);
            }
        }
        p += size;
        if (*p) ++p;
    }
    if (!Tcl_DStringLength(relative) && !directory && count == 1 && req->keep &&
        !(first_size == 1 && *first == '.')) {
        Tcl_DStringAppend(relative, first, (Count)first_size);
    }
    return TCL_OK;
unsafe:
    return fail(req->interp, "PATH", Tcl_NewStringObj("archive contains an unsafe entry path or hard link", -1));
}

static void join_path(Tcl_DString *path, const char *base, const char *leaf)
{
    Tcl_DStringAppend(path, base, -1);
    size_t size = strlen(base);
    if (size && base[size - 1] != '/') Tcl_DStringAppend(path, "/", 1);
    Tcl_DStringAppend(path, leaf, -1);
}

static int copy_data(Request *req)
{
    for (;;) {
        const void *buffer;
        size_t size;
        la_int64_t offset;
        int rc = archive_read_data_block(req->reader, &buffer, &size, &offset);
        if (rc == ARCHIVE_EOF) return TCL_OK;
        if (rc == ARCHIVE_WARN) {
            if (warning(req, "data", req->reader) != TCL_OK) return TCL_ERROR;
        } else if (rc != ARCHIVE_OK) {
            return fail(req->interp, "READ", Tcl_ObjPrintf("unable to read a block: %s", detail(req->reader)));
        }
        rc = (int)archive_write_data_block(req->disk, buffer, size, offset);
        if (rc == ARCHIVE_WARN) {
            if (warning(req, "data", req->disk) != TCL_OK) return TCL_ERROR;
        } else if (rc != ARCHIVE_OK) {
            return fail(req->interp, "WRITE", Tcl_ObjPrintf("unable to write a block: %s", detail(req->disk)));
        }
    }
}

static int extract_entry(Request *req, struct archive_entry *entry)
{
    const char *name = archive_entry_pathname(entry);
    const char *hardlink = archive_entry_hardlink(entry);
    Tcl_DString relative, link_relative, path;
    Tcl_DStringInit(&relative);
    Tcl_DStringInit(&link_relative);
    Tcl_DStringInit(&path);
    int rc = relative_name(req, name, archive_entry_filetype(entry) == AE_IFDIR, &relative);
    if (rc == TCL_OK && hardlink) rc = relative_name(req, hardlink, 0, &link_relative);
    if (rc != TCL_OK || !Tcl_DStringLength(&relative)) goto done;
    if (hardlink) {
        if (!Tcl_DStringLength(&link_relative)) {
            rc = fail(req->interp, "PATH", Tcl_NewStringObj("hard link points to a stripped entry", -1));
            goto done;
        }
        join_path(&path, Tcl_DStringValue(&req->base), Tcl_DStringValue(&link_relative));
        archive_entry_set_hardlink(entry, Tcl_DStringValue(&path));
        Tcl_DStringSetLength(&path, 0);
    }
    if (req->onentry) {
        Tcl_Obj *destination = Tcl_DuplicateObj(req->directory);
        Tcl_Obj *leaf = text_obj(Tcl_DStringValue(&relative));
        Tcl_IncrRefCount(leaf);
        const char *base = Tcl_GetString(destination);
        size_t size = strlen(base);
        if (size && base[size - 1] != '/') Tcl_AppendToObj(destination, "/", 1);
        Tcl_AppendObjToObj(destination, leaf);
        Tcl_DecrRefCount(leaf);
        rc = notify(req, req->onentry, text_obj(name), destination);
        if (rc != TCL_OK) goto done;
    }
    join_path(&path, Tcl_DStringValue(&req->base), Tcl_DStringValue(&relative));
    archive_entry_set_pathname(entry, Tcl_DStringValue(&path));
    int status = archive_write_header(req->disk, entry);
    if (status == ARCHIVE_WARN) {
        rc = warning(req, "writer", req->disk);
    } else if (status != ARCHIVE_OK) {
        rc = fail(req->interp, "WRITE", Tcl_ObjPrintf("unable to extract entry: %s", detail(req->disk)));
    } else if (!hardlink && archive_entry_filetype(entry) == AE_IFREG) {
        rc = copy_data(req);
    }
    if (rc == TCL_OK) {
        status = archive_write_finish_entry(req->disk);
        if (status == ARCHIVE_WARN) rc = warning(req, "writer", req->disk);
        else if (status != ARCHIVE_OK) {
            rc = fail(req->interp, "WRITE", Tcl_ObjPrintf("unable to write file: %s", detail(req->disk)));
        }
    }
done:
    Tcl_DStringFree(&path);
    Tcl_DStringFree(&link_relative);
    Tcl_DStringFree(&relative);
    return rc;
}

static const char *kind(struct archive_entry *entry)
{
    if (archive_entry_hardlink(entry)) return "hardlink";
    switch (archive_entry_filetype(entry)) {
    case AE_IFREG: return "file";
    case AE_IFDIR: return "directory";
    case AE_IFLNK: return "symlink";
    case AE_IFIFO: return "fifo";
    case AE_IFCHR: return "character";
    case AE_IFBLK: return "block";
    case AE_IFSOCK: return "socket";
    default: return "unknown";
    }
}

static void field(Tcl_Obj *result, const char *key, Tcl_Obj *value)
{
    Tcl_DictObjPut(NULL, result, Tcl_NewStringObj(key, -1), value);
}

static int inspect_entry(Request *req, Tcl_Obj *entries, struct archive_entry *entry)
{
    const char *name = archive_entry_pathname(entry);
    if (!name) return fail(req->interp, "READ", Tcl_NewStringObj("archive entry has no pathname", -1));
    Tcl_Obj *record = Tcl_NewDictObj();
    field(record, "path", text_obj(name));
    field(record, "type", Tcl_NewStringObj(kind(entry), -1));
    field(record, "mode", Tcl_NewIntObj(archive_entry_perm(entry)));
    if (archive_entry_size_is_set(entry))
        field(record, "size", Tcl_NewWideIntObj(archive_entry_size(entry)));
    if (archive_entry_mtime_is_set(entry))
        field(record, "mtime", Tcl_NewWideIntObj(archive_entry_mtime(entry)));
    const char *target = archive_entry_hardlink(entry);
    if (!target) target = archive_entry_symlink(entry);
    if (target) field(record, "target", text_obj(target));
    return Tcl_ListObjAppendElement(req->interp, entries, record);
}

static int archive_cmd(ClientData extract, Tcl_Interp *interp, int objc, Tcl_Obj *const objv[])
{
    Request req = {0};
    req.interp = interp;
    int end = objc - (extract ? 2 : 1);
    if (end < 1) goto usage;
    for (int i = 1; i < end; ++i) {
        const char *opt = Tcl_GetString(objv[i]);
        if (!strcmp(opt, "--") && i + 1 == end) break;
        if (!extract || i + 1 >= end) goto usage;
        Tcl_Obj *value = objv[++i];
        if (!strcmp(opt, "-stripcomponents")) {
            if (Tcl_GetIntFromObj(interp, value, &req.strip) != TCL_OK) return TCL_ERROR;
            if (req.strip < 0) return fail(interp, "OPTION",
                Tcl_NewStringObj("-stripcomponents must be a nonnegative integer", -1));
        } else if (!strcmp(opt, "-keeptoplevel")) {
            if (Tcl_GetBooleanFromObj(interp, value, &req.keep) != TCL_OK) return TCL_ERROR;
        } else if (!strcmp(opt, "-onentry") || !strcmp(opt, "-onwarning")) {
            Count size;
            if (Tcl_ListObjLength(interp, value, &size) != TCL_OK) return TCL_ERROR;
            Tcl_Obj **callback = !strcmp(opt, "-onentry") ? &req.onentry : &req.onwarning;
            *callback = size ? value : NULL;
        } else {
            return fail(interp, "OPTION", Tcl_ObjPrintf("unknown option \"%s\"", opt));
        }
    }
    req.filename = objv[end];
    Tcl_DStringInit(&req.base);
    int rc = read_open(&req);
    Tcl_Obj *entries = NULL;
    if (rc == TCL_OK && extract) {
        req.directory = objv[end + 1];
        rc = native_path(interp, req.directory, 1, &req.base);
        if (rc == TCL_OK) {
            req.disk = archive_write_disk_new();
            if (!req.disk) rc = fail(interp, "WRITE", Tcl_NewStringObj("unable to allocate archive writer", -1));
        }
        if (rc == TCL_OK) {
            archive_write_disk_set_options(req.disk, ARCHIVE_EXTRACT_PERM | ARCHIVE_EXTRACT_TIME |
                ARCHIVE_EXTRACT_SECURE_NODOTDOT | ARCHIVE_EXTRACT_SECURE_SYMLINKS);
            archive_write_disk_set_standard_lookup(req.disk);
        }
    } else if (rc == TCL_OK) {
        entries = Tcl_NewListObj(0, NULL);
        Tcl_IncrRefCount(entries);
    }
    while (rc == TCL_OK) {
        struct archive_entry *entry = NULL;
        int done;
        rc = next_header(&req, &entry, &done);
        if (rc != TCL_OK || done) break;
        rc = extract ? extract_entry(&req, entry) : inspect_entry(&req, entries, entry);
    }
    if (req.disk) {
        int status = archive_write_close(req.disk);
        if (status == ARCHIVE_WARN && rc == TCL_OK) rc = warning(&req, "writer", req.disk);
        else if (status != ARCHIVE_OK && rc == TCL_OK)
            rc = fail(interp, "WRITE", Tcl_ObjPrintf("unable to finish extraction: %s", detail(req.disk)));
        archive_write_free(req.disk);
    }
    if (req.reader) {
        int status = archive_read_free(req.reader);
        if (status != ARCHIVE_OK && rc == TCL_OK) rc = fail(interp, "READ",
            Tcl_ObjPrintf("error while closing archive \"%s\": %d", Tcl_GetString(req.filename), status));
    }
    Tcl_DStringFree(&req.base);
    if (entries) {
        if (rc == TCL_OK) Tcl_SetObjResult(interp, entries);
        Tcl_DecrRefCount(entries);
    }
    return rc;
usage:
    Tcl_WrongNumArgs(interp, 1, objv, extract ?
        "?-stripcomponents count? ?-keeptoplevel boolean? ?-onentry prefix? ?-onwarning prefix? ?--? archive directory" :
        "?--? archive");
    return TCL_ERROR;
}

DLLEXPORT int Tarchive_Init(Tcl_Interp *interp)
{
#if TCL_MAJOR_VERSION >= 9
    if (!Tcl_InitStubs(interp, "9.0", 0)) return TCL_ERROR;
#else
    if (!Tcl_InitStubs(interp, "8.6", 0)) return TCL_ERROR;
#endif
    if (!Tcl_CreateNamespace(interp, "::tarchive", NULL, NULL)) return TCL_ERROR;
    Tcl_CreateObjCommand(interp, "::tarchive::entries", archive_cmd, NULL, NULL);
    Tcl_CreateObjCommand(interp, "::tarchive::extract", archive_cmd, (ClientData)1, NULL);
    return Tcl_PkgProvide(interp, "tarchive", PACKAGE_VERSION);
}
