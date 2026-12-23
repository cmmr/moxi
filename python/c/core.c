/*
 * core.c - the extension module moxi._core: a thin layer over moxi.h.
 *
 * It opens files, hands out records as tuples and decoded arrays as buffers,
 * and passes buffers to the writer. Everything else, from choosing types to
 * putting matrices together, is Python code in src/moxi. NumPy is not needed
 * to compile this file.
 *
 * It compiles against the limited API of Python 3.11 and later (where that
 * API gained the buffer protocol), and against the full API of 3.9 and 3.10;
 * setup.py decides.
 *
 * Record numbers are Python integers that count from 0; NONE (0xFFFFFFFF)
 * stands for "no such object", as in the file format.
 *
 * SPDX-License-Identifier: MIT
 */
#define PY_SSIZE_T_CLEAN
#include <Python.h>

#include "moxi.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The largest block this reader decodes (spec 5.3), 16 GiB. */
#define CORE_MAX_BLOCK ((uint64_t)1 << 34)

static PyObject *MoxiError;
static PyObject *FileType, *BufferType, *WriterType;

/* ---- memory ---------------------------------------------------------------- */

/* The library gets these, so that a decoded buffer can outlive its file and
 * be freed by the object that holds it. */
static void *core_alloc(void *ctx, size_t n)
{
    (void)ctx;
    return malloc(n);
}

static void core_release(void *ctx, void *p)
{
    (void)ctx;
    free(p);
}

/* ---- errors ---------------------------------------------------------------- */

/* Raises MoxiError with text that need not be complete UTF-8. */
static PyObject *core_error(const char *text)
{
    PyObject *s = PyUnicode_DecodeUTF8(text, (Py_ssize_t)strlen(text), "replace");
    if (s != NULL) {
        PyErr_SetObject(MoxiError, s);
        Py_DECREF(s);
    }
    return NULL;
}

/* Raises the exception for a status code of the library. io_errno is the
 * error of the operating system behind MOXI_E_IO, or 0. */
static PyObject *core_status(int rc, const char *detail, int io_errno)
{
    char msg[512];
    if (rc == MOXI_E_NOMEM) return PyErr_NoMemory();
    if (rc == MOXI_E_IO && io_errno != 0) {
        errno = io_errno;
        return PyErr_SetFromErrno(PyExc_OSError);
    }
    if (rc == MOXI_E_ARG && detail != NULL && detail[0] != '\0') return core_error(detail);
    snprintf(msg, sizeof msg, "%s: %s", moxi_strerror(rc), detail != NULL ? detail : "");
    return core_error(msg);
}

/* ---- files ------------------------------------------------------------------ */

/* Opens a file by its Python name. On failure an OSError is set. */
static FILE *core_fopen(PyObject *path, int writing)
{
    FILE *fp;
#ifdef _WIN32
    wchar_t *name = PyUnicode_AsWideCharString(path, NULL);
    if (name == NULL) return NULL;
    fp = _wfopen(name, writing ? L"wb" : L"rb");
    PyMem_Free(name);
#else
    PyObject *bytes = NULL;
    if (!PyUnicode_FSConverter(path, &bytes)) return NULL;
    fp = fopen(PyBytes_AsString(bytes), writing ? "wb" : "rb");
    Py_DECREF(bytes);
#endif
    if (fp == NULL) PyErr_SetFromErrnoWithFilenameObject(PyExc_OSError, path);
    return fp;
}

static int core_seek(FILE *fp, uint64_t offset, int whence)
{
#ifdef _WIN32
    return _fseeki64(fp, (long long)offset, whence);
#else
    return fseeko(fp, (off_t)offset, whence);
#endif
}

static int core_read_at(void *ctx, uint64_t offset, void *buf, size_t n)
{
    FILE *fp = (FILE *)ctx;
    if (core_seek(fp, offset, SEEK_SET) != 0) return 1;
    return fread(buf, 1, n, fp) == n ? 0 : 1;
}

static int core_file_size(FILE *fp, uint64_t *size)
{
    long long pos;
    if (core_seek(fp, 0, SEEK_END) != 0) return 1;
#ifdef _WIN32
    pos = _ftelli64(fp);
#else
    pos = (long long)ftello(fp);
#endif
    if (pos < 0) return 1;
    *size = (uint64_t)pos;
    return 0;
}

/* ---- Buffer: a block of decoded memory ---------------------------------------- */

typedef struct {
    PyObject_HEAD
    void *ptr;
    Py_ssize_t size;
} Buffer;

/* Takes over ptr, also on failure. */
static PyObject *buffer_new(void *ptr, uint64_t size)
{
    Buffer *b;
    if (size > (uint64_t)PY_SSIZE_T_MAX) {
        free(ptr);
        return PyErr_NoMemory();
    }
    b = (Buffer *)PyType_GenericAlloc((PyTypeObject *)BufferType, 0);
    if (b == NULL) {
        free(ptr);
        return NULL;
    }
    b->ptr = ptr;
    b->size = (Py_ssize_t)size;
    return (PyObject *)b;
}

static int buffer_get(PyObject *self, Py_buffer *view, int flags)
{
    static char empty[8];
    Buffer *b = (Buffer *)self;
    return PyBuffer_FillInfo(view, self, b->ptr != NULL ? b->ptr : empty, b->ptr != NULL ? b->size : 0, 0, flags);
}

static void core_free_object(PyObject *self)
{
    PyTypeObject *tp = Py_TYPE(self);
    freefunc release = (freefunc)PyType_GetSlot(tp, Py_tp_free);
    release(self);
    Py_DECREF(tp);
}

static void buffer_dealloc(PyObject *self)
{
    free(((Buffer *)self)->ptr);
    core_free_object(self);
}

static PyType_Slot buffer_slots[] = {
    {Py_tp_doc, "Memory that holds one part of a decoded array."},
    {Py_tp_dealloc, buffer_dealloc},
    {Py_bf_getbuffer, buffer_get},
    {0, NULL},
};

static PyType_Spec buffer_spec = {"moxi._core.Buffer", sizeof(Buffer), 0, Py_TPFLAGS_DEFAULT, buffer_slots};

/* ---- File: reading -------------------------------------------------------------- */

typedef struct {
    PyObject_HEAD
    moxi_file *file;
    FILE *fp;
    int busy; /* a call that released the GIL is running */
} File;

static void file_release(File *f)
{
    if (f->file != NULL) moxi_close(f->file);
    if (f->fp != NULL) fclose(f->fp);
    f->file = NULL;
    f->fp = NULL;
}

static void file_dealloc(PyObject *self)
{
    file_release((File *)self);
    core_free_object(self);
}

static File *file_ready(PyObject *self)
{
    File *f = (File *)self;
    if (f->busy) core_error("the file is in use by another thread");
    else if (f->file == NULL) core_error("the file is closed");
    else return f;
    return NULL;
}

static PyObject *file_open(PyObject *module, PyObject *path)
{
    moxi_source src;
    moxi_open_options oo;
    char err[256] = "";
    File *f = (File *)PyType_GenericAlloc((PyTypeObject *)FileType, 0);
    int rc, sized;
    (void)module;
    if (f == NULL) return NULL;
    f->fp = core_fopen(path, 0);
    if (f->fp == NULL) {
        Py_DECREF(f);
        return NULL;
    }
    memset(&src, 0, sizeof src);
    memset(&oo, 0, sizeof oo);
    src.read_at = core_read_at;
    src.ctx = f->fp;
    oo.allocator.alloc = core_alloc;
    oo.allocator.release = core_release;
    oo.max_block_size = CORE_MAX_BLOCK;
    oo.errbuf = err;
    oo.errbuf_size = sizeof err;
    rc = MOXI_E_IO;
    f->busy = 1;
    Py_BEGIN_ALLOW_THREADS
    sized = core_file_size(f->fp, &src.size) == 0;
    if (sized) rc = moxi_open(&src, &oo, &f->file);
    Py_END_ALLOW_THREADS
    f->busy = 0;
    if (rc != MOXI_OK) {
        f->file = NULL;
        core_status(rc, sized ? err : "cannot find the size of the file", 0);
        Py_DECREF(f);
        return NULL;
    }
    return (PyObject *)f;
}

static PyObject *file_close(PyObject *self, PyObject *unused)
{
    (void)unused;
    if (((File *)self)->busy) return core_error("the file is in use by another thread");
    file_release((File *)self);
    Py_RETURN_NONE;
}

static PyObject *file_validate(PyObject *self, PyObject *unused)
{
    File *f = file_ready(self);
    int rc;
    (void)unused;
    if (f == NULL) return NULL;
    f->busy = 1;
    Py_BEGIN_ALLOW_THREADS
    rc = moxi_validate(f->file);
    Py_END_ALLOW_THREADS
    f->busy = 0;
    if (rc != MOXI_OK) return core_status(rc, moxi_errmsg(f->file), 0);
    Py_RETURN_NONE;
}

static PyObject *core_str(moxi_str s) { return PyUnicode_DecodeUTF8(s.len > 0 ? s.ptr : "", (Py_ssize_t)s.len, "strict"); }

/* ---- one tuple per record. "N" takes over the reference and passes on NULL. */

static PyObject *rec_axis(const moxi_file *f, uint32_t i)
{
    moxi_axis x;
    moxi_get_axis(f, i, &x);
    return Py_BuildValue("(NiIK)", core_str(x.name), (int)x.role, x.ids_array, (unsigned long long)x.length);
}

static PyObject *rec_field(const moxi_file *f, uint32_t i)
{
    moxi_field x;
    moxi_get_field(f, i, &x);
    return Py_BuildValue("(NiIII)", core_str(x.name), (int)x.owner_type, x.owner, x.array, x.reason_array);
}

static PyObject *rec_matrix(const moxi_file *f, uint32_t i)
{
    moxi_matrix x;
    moxi_get_matrix(f, i, &x);
    return Py_BuildValue("(NIIIIKKKIIiiO)", core_str(x.name), x.row_axis, x.col_axis, x.row_map, x.col_map,
                         (unsigned long long)x.n_rows, (unsigned long long)x.n_cols, (unsigned long long)x.n_stored,
                         x.first_chunk, x.n_chunks, (int)x.elem_type, (int)x.layout,
                         (x.flags & MOXI_MATRIX_SYMMETRIC) != 0 ? Py_True : Py_False);
}

static PyObject *rec_chunk(const moxi_file *f, uint32_t i)
{
    moxi_chunk x;
    moxi_get_chunk(f, i, &x);
    return Py_BuildValue("(KKIII)", (unsigned long long)x.row_start, (unsigned long long)x.row_count, x.values_array,
                         x.indices_array, x.offsets_array);
}

static PyObject *rec_tree(const moxi_file *f, uint32_t i)
{
    moxi_tree x;
    moxi_get_tree(f, i, &x);
    return Py_BuildValue("(NIOKIIII)", core_str(x.name), x.axis, (x.flags & MOXI_TREE_ROOTED) != 0 ? Py_True : Py_False,
                         (unsigned long long)x.n_nodes, x.parent_array, x.length_array, x.label_array, x.support_array);
}

static PyObject *rec_hierarchy(const moxi_file *f, uint32_t i)
{
    moxi_hierarchy x;
    moxi_get_hierarchy(f, i, &x);
    return Py_BuildValue("(NIII)", core_str(x.name), x.axis, x.first_level, x.n_levels);
}

static PyObject *rec_level(const moxi_file *f, uint32_t i)
{
    moxi_level x;
    moxi_get_level(f, i, &x);
    return Py_BuildValue("(II)", x.field, x.confidence_field);
}

static PyObject *rec_attr(const moxi_file *f, uint32_t i)
{
    moxi_attr x;
    moxi_get_attr(f, i, &x);
    return Py_BuildValue("(NiIIO)", core_str(x.key), (int)x.owner_type, x.owner, x.array,
                         (x.flags & MOXI_ATTR_SCALAR) != 0 ? Py_True : Py_False);
}

/* Sets a member of a dict and drops the reference to v, which may be NULL. */
static int set_member(PyObject *dict, const char *key, PyObject *v)
{
    int rc;
    if (v == NULL) return -1;
    rc = PyDict_SetItemString(dict, key, v);
    Py_DECREF(v);
    return rc;
}

static int set_table(PyObject *dict, const char *key, const moxi_file *f, uint32_t n,
                     PyObject *(*record)(const moxi_file *, uint32_t))
{
    PyObject *list = PyList_New((Py_ssize_t)n);
    uint32_t i;
    if (list == NULL) return -1;
    for (i = 0; i < n; i++) {
        PyObject *r = record(f, i);
        if (r == NULL) {
            Py_DECREF(list);
            return -1;
        }
        PyList_SetItem(list, (Py_ssize_t)i, r); /* takes over r */
    }
    return set_member(dict, key, list);
}

static PyObject *file_directory(PyObject *self, PyObject *unused)
{
    File *f = file_ready(self);
    PyObject *d;
    moxi_info x;
    uint32_t def = MOXI_NONE;
    char sha[65];
    (void)unused;
    if (f == NULL) return NULL;
    moxi_get_info(f->file, &x);
    moxi_sha256_text(x.sha256, sha);
    if (moxi_default_matrix(f->file, &def) != MOXI_OK) def = MOXI_NONE;
    d = PyDict_New();
    if (d == NULL) return NULL;
    if (set_member(d, "version", Py_BuildValue("(ii)", (int)x.major, (int)x.minor)) < 0 ||
        set_member(d, "sha256", PyUnicode_FromString(sha)) < 0 ||
        set_member(d, "file_size", PyLong_FromUnsignedLongLong(x.file_size)) < 0 ||
        set_member(d, "default_matrix", PyLong_FromUnsignedLong(def)) < 0 ||
        set_table(d, "axes", f->file, x.n_axes, rec_axis) < 0 ||
        set_table(d, "fields", f->file, x.n_fields, rec_field) < 0 ||
        set_table(d, "matrices", f->file, x.n_matrices, rec_matrix) < 0 ||
        set_table(d, "chunks", f->file, x.n_chunks, rec_chunk) < 0 ||
        set_table(d, "trees", f->file, x.n_trees, rec_tree) < 0 ||
        set_table(d, "hierarchies", f->file, x.n_hierarchies, rec_hierarchy) < 0 ||
        set_table(d, "levels", f->file, x.n_levels, rec_level) < 0 ||
        set_table(d, "attributes", f->file, x.n_attrs, rec_attr) < 0) {
        Py_DECREF(d);
        return NULL;
    }
    return d;
}

/* Decodes an array without the GIL. On failure an exception is set. */
static int file_decode(File *f, PyObject *number, moxi_array *a)
{
    unsigned long no = PyLong_AsUnsignedLong(number);
    int rc;
    if (no == (unsigned long)-1 && PyErr_Occurred()) return -1;
    if (no >= MOXI_NONE) {
        core_error("there is no such array");
        return -1;
    }
    f->busy = 1;
    Py_BEGIN_ALLOW_THREADS
    rc = moxi_read_array(f->file, (uint32_t)no, a);
    Py_END_ALLOW_THREADS
    f->busy = 0;
    if (rc != MOXI_OK) {
        core_status(rc, moxi_errmsg(f->file), 0);
        return -1;
    }
    return 0;
}

/* The records and buffers of a decoded array: (type, logical, flags,
 * child_array, logical_param, length, validity, data, extra), where validity
 * and extra may be None. */
static PyObject *file_array(PyObject *self, PyObject *number)
{
    File *f = file_ready(self);
    moxi_array a;
    PyObject *part[3] = {NULL, NULL, NULL};
    const void *ptr[3];
    uint64_t size[3];
    int i;
    if (f == NULL || file_decode(f, number, &a) < 0) return NULL;
    ptr[0] = a.validity;
    ptr[1] = a.data;
    ptr[2] = a.extra;
    size[0] = a.length / 8 + (a.length % 8 != 0);
    size[1] = a.data_size;
    size[2] = a.extra_size;
    /* From here on the buffers belong to Python objects, or are freed. */
    for (i = 0; i < 3; i++) {
        if (ptr[i] == NULL) {
            Py_INCREF(Py_None);
            part[i] = Py_None;
        } else {
            part[i] = buffer_new((void *)ptr[i], size[i]);
        }
    }
    if (part[0] == NULL || part[1] == NULL || part[2] == NULL) {
        for (i = 0; i < 3; i++) Py_XDECREF(part[i]);
        return NULL;
    }
    return Py_BuildValue("(iiiIIKNNN)", (int)a.type, (int)a.logical, (int)a.flags, a.child_array, a.logical_param,
                         (unsigned long long)a.length, part[0], part[1], part[2]);
}

/* A string array as a list of str, with None for missing elements. */
static PyObject *file_strings(PyObject *self, PyObject *number)
{
    File *f = file_ready(self);
    moxi_array a;
    PyObject *list = NULL;
    const uint64_t *off;
    uint64_t i;
    if (f == NULL || file_decode(f, number, &a) < 0) return NULL;
    if (a.type != MOXI_STRING) {
        core_error("the array does not hold strings");
    } else if (a.length > (uint64_t)PY_SSIZE_T_MAX) {
        PyErr_NoMemory();
    } else {
        off = (const uint64_t *)a.data;
        list = PyList_New((Py_ssize_t)a.length);
        for (i = 0; list != NULL && i < a.length; i++) {
            PyObject *s;
            if (MOXI_IS_VALID(&a, i)) {
                s = PyUnicode_DecodeUTF8((const char *)a.extra + off[i], (Py_ssize_t)(off[i + 1] - off[i]), "strict");
            } else {
                Py_INCREF(Py_None);
                s = Py_None;
            }
            if (s == NULL) Py_CLEAR(list);
            else PyList_SetItem(list, (Py_ssize_t)i, s); /* takes over s */
        }
    }
    moxi_free_array(f->file, &a);
    return list;
}

/* The record of an array, without decoding it: (type, logical, flags,
 * child_array, logical_param, length, null_count). */
static PyObject *file_array_info(PyObject *self, PyObject *number)
{
    File *f = file_ready(self);
    unsigned long no;
    moxi_array_info a;
    if (f == NULL) return NULL;
    no = PyLong_AsUnsignedLong(number);
    if (no == (unsigned long)-1 && PyErr_Occurred()) return NULL;
    if (no >= MOXI_NONE || moxi_get_array(f->file, (uint32_t)no, &a) != MOXI_OK)
        return core_error("there is no such array");
    return Py_BuildValue("(iiiIIKK)", (int)a.type, (int)a.logical, (int)a.flags, a.child_array, a.logical_param,
                         (unsigned long long)a.length, (unsigned long long)a.null_count);
}

static PyMethodDef file_methods[] = {
    {"close", file_close, METH_NOARGS, "Closes the file. Arrays that were read stay."},
    {"validate", file_validate, METH_NOARGS, "Checks every rule of the format and the hash."},
    {"directory", file_directory, METH_NOARGS, "All records but those of arrays, as a dict."},
    {"array_info", file_array_info, METH_O, "The record of one array."},
    {"array", file_array, METH_O, "Decodes one array."},
    {"strings", file_strings, METH_O, "Decodes one string array into a list."},
    {NULL, NULL, 0, NULL},
};

static PyType_Slot file_slots[] = {
    {Py_tp_doc, "An open moxi file."},
    {Py_tp_dealloc, file_dealloc},
    {Py_tp_methods, file_methods},
    {0, NULL},
};

static PyType_Spec file_spec = {"moxi._core.File", sizeof(File), 0, Py_TPFLAGS_DEFAULT, file_slots};

/* ---- Writer --------------------------------------------------------------------- */

typedef struct {
    PyObject_HEAD
    moxi_writer *w;
    FILE *fp;
    int io_errno; /* why the last write failed */
    int busy;
} Writer;

static int writer_sink(void *ctx, const void *buf, size_t n)
{
    Writer *w = (Writer *)ctx;
    errno = 0;
    if (fwrite(buf, 1, n, w->fp) == n) return 0;
    w->io_errno = errno;
    return 1;
}

static void writer_release(Writer *w)
{
    if (w->w != NULL) moxi_writer_close(w->w);
    if (w->fp != NULL) fclose(w->fp);
    w->w = NULL;
    w->fp = NULL;
}

static void writer_dealloc(PyObject *self)
{
    writer_release((Writer *)self);
    core_free_object(self);
}

static Writer *writer_ready(PyObject *self)
{
    Writer *w = (Writer *)self;
    if (w->busy) core_error("the writer is in use by another thread");
    else if (w->w == NULL) core_error("the writer is closed");
    else return w;
    return NULL;
}

static PyObject *writer_fail(Writer *w, int rc) { return core_status(rc, moxi_writer_errmsg(w->w), w->io_errno); }

/* writer_open(path, level, any_key); level 0 writes without compression. */
static PyObject *writer_open(PyObject *module, PyObject *args)
{
    PyObject *path;
    int level, any_key, rc;
    moxi_writer_options o;
    moxi_sink sink;
    Writer *w;
    (void)module;
    if (!PyArg_ParseTuple(args, "Oip:open_writer", &path, &level, &any_key)) return NULL;
    w = (Writer *)PyType_GenericAlloc((PyTypeObject *)WriterType, 0);
    if (w == NULL) return NULL;
    w->fp = core_fopen(path, 1);
    if (w->fp == NULL) {
        Py_DECREF(w);
        return NULL;
    }
    moxi_writer_options_init(&o);
    o.allocator.alloc = core_alloc;
    o.allocator.release = core_release;
    if (level == 0) o.codec = MOXI_CODEC_NONE;
    else o.level = level;
    o.allow_unregistered_keys = any_key;
    sink.write = writer_sink;
    sink.ctx = w;
    rc = moxi_writer_open(&sink, &o, &w->w);
    if (rc != MOXI_OK) {
        w->w = NULL;
        core_status(rc, "cannot start the file", w->io_errno);
        Py_DECREF(w);
        return NULL;
    }
    return (PyObject *)w;
}

static PyObject *writer_close(PyObject *self, PyObject *unused)
{
    (void)unused;
    if (((Writer *)self)->busy) return core_error("the writer is in use by another thread");
    writer_release((Writer *)self);
    Py_RETURN_NONE;
}

static size_t type_width(int type)
{
    switch (type) {
    case MOXI_INT8: case MOXI_UINT8: return 1;
    case MOXI_INT16: case MOXI_UINT16: return 2;
    case MOXI_INT32: case MOXI_UINT32: case MOXI_FLOAT32: return 4;
    default: return 8; /* 64-bit numbers, and the offsets of strings and lists */
    }
}

/* Gets a contiguous buffer of exactly `size` bytes, aligned for `width`. */
static int get_buffer(PyObject *obj, Py_buffer *view, uint64_t size, size_t width)
{
    if (PyObject_GetBuffer(obj, view, PyBUF_SIMPLE) != 0) return -1;
    if ((uint64_t)view->len == size && (uintptr_t)view->buf % width == 0) return 0;
    PyBuffer_Release(view);
    core_error("a buffer has the wrong size or alignment");
    return -1;
}

/* add_array(type, logical, flags, child, param, length, validity, data, extra)
 * -> array number. validity and extra may be None. */
static PyObject *writer_add_array(PyObject *self, PyObject *args)
{
    Writer *w;
    int type, logical, flags, rc = MOXI_E_ARG, have_valid = 0, have_data = 0, have_extra = 0;
    unsigned int child, param;
    unsigned long long length;
    PyObject *validity, *data, *extra, *out = NULL;
    Py_buffer vb, db, eb;
    moxi_array_spec s;
    uint64_t size;
    uint32_t no = MOXI_NONE;

    if (!PyArg_ParseTuple(args, "iiiIIKOOO:add_array", &type, &logical, &flags, &child, &param, &length, &validity,
                          &data, &extra))
        return NULL;
    if ((w = writer_ready(self)) == NULL) return NULL;
    if (type < MOXI_BOOL || type > MOXI_LIST || logical < 0 || logical > MOXI_L_REF || flags < 0 || flags > 0xFFFF)
        return core_error("unknown type");
    if (length >= (unsigned long long)PY_SSIZE_T_MAX / 8) return core_error("the array is too long");
    size = type == MOXI_BOOL ? length / 8 + (length % 8 != 0)
           : type >= MOXI_STRING ? (length + 1) * 8 : length * type_width(type);

    if (validity != Py_None) {
        if (get_buffer(validity, &vb, length / 8 + (length % 8 != 0), 1) < 0) goto done;
        have_valid = 1;
    }
    if (get_buffer(data, &db, size, type == MOXI_BOOL ? 1 : type_width(type)) < 0) goto done;
    have_data = 1;
    if (type == MOXI_STRING) {
        if (get_buffer(extra, &eb, ((const uint64_t *)db.buf)[length], 1) < 0) goto done;
        have_extra = 1;
    }

    memset(&s, 0, sizeof s);
    s.type = (uint8_t)type;
    s.logical = (uint8_t)logical;
    s.flags = (uint16_t)flags;
    s.child_array = child;
    s.logical_param = param;
    s.length = length;
    s.validity = have_valid ? (const uint8_t *)vb.buf : NULL;
    s.data = db.buf;
    s.extra = have_extra ? (const uint8_t *)eb.buf : NULL;
    w->busy = 1;
    Py_BEGIN_ALLOW_THREADS
    rc = moxi_add_array(w->w, &s, &no);
    Py_END_ALLOW_THREADS
    w->busy = 0;
    if (rc != MOXI_OK) writer_fail(w, rc);
    else out = PyLong_FromUnsignedLong(no);
done:
    if (have_valid) PyBuffer_Release(&vb);
    if (have_data) PyBuffer_Release(&db);
    if (have_extra) PyBuffer_Release(&eb);
    return out;
}

/* add_strings(sequence of str or None) -> array number */
static PyObject *writer_add_strings(PyObject *self, PyObject *arg)
{
    Writer *w = writer_ready(self);
    PyObject *items, *out = NULL; /* the tuple keeps the strings, and so their UTF-8, alive */
    const char **strs = NULL;
    uint64_t *lens = NULL;
    Py_ssize_t i, n;
    uint32_t no = MOXI_NONE;
    int rc;
    if (w == NULL) return NULL;
    items = PySequence_Tuple(arg);
    if (items == NULL) return NULL;
    n = PyTuple_Size(items);
    strs = (const char **)calloc((size_t)n + 1, sizeof *strs);
    lens = (uint64_t *)calloc((size_t)n + 1, sizeof *lens);
    if (strs == NULL || lens == NULL) {
        PyErr_NoMemory();
        goto done;
    }
    for (i = 0; i < n; i++) {
        PyObject *s = PyTuple_GetItem(items, i); /* borrowed */
        Py_ssize_t len = 0;
        if (s == Py_None) continue;
        strs[i] = PyUnicode_AsUTF8AndSize(s, &len);
        if (strs[i] == NULL) goto done;
        lens[i] = (uint64_t)len;
    }
    w->busy = 1;
    Py_BEGIN_ALLOW_THREADS
    rc = moxi_add_strings(w->w, strs, lens, (uint64_t)n, &no);
    Py_END_ALLOW_THREADS
    w->busy = 0;
    if (rc != MOXI_OK) writer_fail(w, rc);
    else out = PyLong_FromUnsignedLong(no);
done:
    free((void *)strs);
    free(lens);
    Py_DECREF(items);
    return out;
}

/* The result of adding a record. `no` is a pointer, since the call that sets
 * it may be an argument next to it. */
static PyObject *writer_result(Writer *w, int rc, const uint32_t *no)
{
    if (rc != MOXI_OK) return writer_fail(w, rc);
    if (no != NULL) return PyLong_FromUnsignedLong(*no);
    Py_RETURN_NONE;
}

/* add_axis(name, role, ids_array) -> axis number */
static PyObject *writer_add_axis(PyObject *self, PyObject *args)
{
    Writer *w;
    const char *name;
    Py_ssize_t len;
    int role;
    unsigned int ids;
    uint32_t no = MOXI_NONE;
    if (!PyArg_ParseTuple(args, "s#iI:add_axis", &name, &len, &role, &ids)) return NULL;
    if ((w = writer_ready(self)) == NULL) return NULL;
    return writer_result(w, moxi_add_axis(w->w, name, (size_t)len, (uint8_t)role, ids, &no), &no);
}

/* add_field(owner_type, owner, name, array, reason_array) -> field handle */
static PyObject *writer_add_field(PyObject *self, PyObject *args)
{
    Writer *w;
    const char *name;
    Py_ssize_t len;
    int owner_type;
    unsigned int owner, array, reason;
    uint32_t no = MOXI_NONE;
    if (!PyArg_ParseTuple(args, "iIs#II:add_field", &owner_type, &owner, &name, &len, &array, &reason)) return NULL;
    if ((w = writer_ready(self)) == NULL) return NULL;
    return writer_result(w, moxi_add_field(w->w, (uint8_t)owner_type, owner, name, (size_t)len, array, reason, &no), &no);
}

/* add_attr(owner_type, owner, key, array, scalar) */
static PyObject *writer_add_attr(PyObject *self, PyObject *args)
{
    Writer *w;
    const char *key;
    Py_ssize_t len;
    int owner_type, scalar;
    unsigned int owner, array;
    if (!PyArg_ParseTuple(args, "iIs#Ip:add_attr", &owner_type, &owner, &key, &len, &array, &scalar)) return NULL;
    if ((w = writer_ready(self)) == NULL) return NULL;
    return writer_result(w, moxi_add_attr(w->w, (uint8_t)owner_type, owner, key, (size_t)len, array, scalar), NULL);
}

/* add_tree(name, axis, rooted, n_nodes, parent, length, label, support) */
static PyObject *writer_add_tree(PyObject *self, PyObject *args)
{
    Writer *w;
    Py_ssize_t len;
    unsigned int axis, parent, length, label, support;
    unsigned long long n_nodes;
    uint32_t no = MOXI_NONE;
    moxi_tree_spec t;
    memset(&t, 0, sizeof t);
    if (!PyArg_ParseTuple(args, "s#IpKIIII:add_tree", &t.name, &len, &axis, &t.rooted, &n_nodes, &parent, &length,
                          &label, &support))
        return NULL;
    if ((w = writer_ready(self)) == NULL) return NULL;
    t.name_len = (size_t)len;
    t.axis = axis;
    t.n_nodes = n_nodes;
    t.parent_array = parent;
    t.length_array = length;
    t.label_array = label;
    t.support_array = support;
    return writer_result(w, moxi_add_tree(w->w, &t, &no), &no);
}

/* add_hierarchy(name, axis, fields, confidence): two buffers of uint32 */
static PyObject *writer_add_hierarchy(PyObject *self, PyObject *args)
{
    Writer *w;
    const char *name;
    Py_ssize_t len;
    unsigned int axis;
    PyObject *fields, *confidence, *out = NULL;
    Py_buffer fb, cb;
    uint32_t no = MOXI_NONE;
    if (!PyArg_ParseTuple(args, "s#IOO:add_hierarchy", &name, &len, &axis, &fields, &confidence)) return NULL;
    if ((w = writer_ready(self)) == NULL) return NULL;
    if (PyObject_GetBuffer(fields, &fb, PyBUF_SIMPLE) != 0) return NULL;
    if (fb.len % 4 != 0 || fb.len / 4 > 0x7FFFFFFF || (uintptr_t)fb.buf % 4 != 0)
        core_error("a buffer has the wrong size or alignment");
    else if (get_buffer(confidence, &cb, (uint64_t)fb.len, 4) == 0) {
        out = writer_result(w, moxi_add_hierarchy(w->w, name, (size_t)len, axis, (const uint32_t *)fb.buf,
                                                  (const uint32_t *)cb.buf, (uint32_t)(fb.len / 4), &no), &no);
        PyBuffer_Release(&cb);
    }
    PyBuffer_Release(&fb);
    return out;
}

/* begin_matrix(name, row_axis, col_axis, row_map, col_map, n_rows, n_cols,
 * symmetric, elem_type, layout) -> matrix number */
static PyObject *writer_begin_matrix(PyObject *self, PyObject *args)
{
    Writer *w;
    Py_ssize_t len;
    unsigned int row_axis, col_axis, row_map, col_map;
    unsigned long long n_rows, n_cols;
    int type, layout;
    uint32_t no = MOXI_NONE;
    moxi_matrix_spec m;
    memset(&m, 0, sizeof m);
    if (!PyArg_ParseTuple(args, "s#IIIIKKpii:begin_matrix", &m.name, &len, &row_axis, &col_axis, &row_map, &col_map,
                          &n_rows, &n_cols, &m.symmetric, &type, &layout))
        return NULL;
    if ((w = writer_ready(self)) == NULL) return NULL;
    m.name_len = (size_t)len;
    m.row_axis = row_axis;
    m.col_axis = col_axis;
    m.row_map = row_map;
    m.col_map = col_map;
    m.n_rows = n_rows;
    m.n_cols = n_cols;
    return writer_result(w, moxi_begin_matrix(w->w, &m, (uint8_t)type, (uint8_t)layout, &no), &no);
}

/* add_chunk(matrix, row_count, values, indices, offsets) */
static PyObject *writer_add_chunk(PyObject *self, PyObject *args)
{
    Writer *w;
    unsigned int matrix, values, indices, offsets;
    unsigned long long rows;
    if (!PyArg_ParseTuple(args, "IKIII:add_chunk", &matrix, &rows, &values, &indices, &offsets)) return NULL;
    if ((w = writer_ready(self)) == NULL) return NULL;
    return writer_result(w, moxi_add_chunk(w->w, matrix, rows, values, indices, offsets), NULL);
}

/* finish(file_written, file_writer) -> the hash as text. Closes the file. */
static PyObject *writer_finish(PyObject *self, PyObject *args)
{
    Writer *w;
    long long written;
    const char *program;
    uint8_t sha[32];
    char text[65];
    int rc, bad;
    if (!PyArg_ParseTuple(args, "Ls:finish", &written, &program)) return NULL;
    if ((w = writer_ready(self)) == NULL) return NULL;
    rc = moxi_set_file_written(w->w, (int64_t)written);
    if (rc == MOXI_OK) rc = moxi_set_file_writer(w->w, program);
    if (rc == MOXI_OK) {
        w->busy = 1;
        Py_BEGIN_ALLOW_THREADS
        rc = moxi_writer_finish(w->w);
        Py_END_ALLOW_THREADS
        w->busy = 0;
    }
    if (rc == MOXI_OK) rc = moxi_writer_sha256(w->w, sha);
    if (rc != MOXI_OK) return writer_fail(w, rc);
    bad = fclose(w->fp);
    w->fp = NULL;
    if (bad != 0) return PyErr_SetFromErrno(PyExc_OSError);
    writer_release(w);
    moxi_sha256_text(sha, text);
    return PyUnicode_FromString(text);
}

static PyMethodDef writer_methods[] = {
    {"close", writer_close, METH_NOARGS, "Closes the file, finished or not."},
    {"add_array", writer_add_array, METH_VARARGS, "Adds an array from buffers."},
    {"add_strings", writer_add_strings, METH_O, "Adds an array of str or None."},
    {"add_axis", writer_add_axis, METH_VARARGS, "Adds an axis."},
    {"add_field", writer_add_field, METH_VARARGS, "Adds a field."},
    {"add_attr", writer_add_attr, METH_VARARGS, "Adds an attribute."},
    {"add_tree", writer_add_tree, METH_VARARGS, "Adds a tree."},
    {"add_hierarchy", writer_add_hierarchy, METH_VARARGS, "Adds a hierarchy."},
    {"begin_matrix", writer_begin_matrix, METH_VARARGS, "Starts a matrix."},
    {"add_chunk", writer_add_chunk, METH_VARARGS, "Adds a chunk to the matrix that was started last."},
    {"finish", writer_finish, METH_VARARGS, "Writes the directory and closes the file."},
    {NULL, NULL, 0, NULL},
};

static PyType_Slot writer_slots[] = {
    {Py_tp_doc, "A moxi file that is being written."},
    {Py_tp_dealloc, writer_dealloc},
    {Py_tp_methods, writer_methods},
    {0, NULL},
};

static PyType_Spec writer_spec = {"moxi._core.Writer", sizeof(Writer), 0, Py_TPFLAGS_DEFAULT, writer_slots};

/* ---- module ------------------------------------------------------------------------ */

static PyMethodDef core_methods[] = {
    {"open_file", file_open, METH_O, "Opens a file for reading."},
    {"open_writer", writer_open, METH_VARARGS, "Starts a new file."},
    {NULL, NULL, 0, NULL},
};

static struct PyModuleDef core_module = {
    PyModuleDef_HEAD_INIT, "_core", "Private. The C library behind the package moxi.", -1, core_methods,
    NULL, NULL, NULL, NULL,
};

PyMODINIT_FUNC PyInit__core(void)
{
    PyObject *m = PyModule_Create(&core_module);
    if (m == NULL) return NULL;
    if (MoxiError == NULL)
        MoxiError = PyErr_NewExceptionWithDoc(
            "moxi.MoxiError",
            "A file that is not a valid moxi file, or content that cannot be stored in one.", PyExc_ValueError, NULL);
    if (BufferType == NULL) BufferType = PyType_FromSpec(&buffer_spec);
    if (FileType == NULL) FileType = PyType_FromSpec(&file_spec);
    if (WriterType == NULL) WriterType = PyType_FromSpec(&writer_spec);
    if (MoxiError == NULL || BufferType == NULL || FileType == NULL || WriterType == NULL) goto fail;
    Py_INCREF(MoxiError);
    if (PyModule_AddObject(m, "MoxiError", MoxiError) < 0) {
        Py_DECREF(MoxiError);
        goto fail;
    }
    if (PyModule_AddStringConstant(m, "LIBRARY_VERSION", MOXI_LIBRARY_VERSION) < 0) goto fail;
    return m;
fail:
    Py_DECREF(m);
    return NULL;
}
