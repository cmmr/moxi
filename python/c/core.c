/*
 * core.c - the extension module moxi._core: a thin layer over moxi.h.
 *
 * It hands out records as tuples and decoded arrays and matrices as buffers,
 * and passes the memory of arrays to the writer as it is. The library chooses
 * stored types and layouts; what Python values become is Python code in src/moxi.
 * NumPy is not needed to compile this file.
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

/* The largest block this reader decodes (spec D17.2), 16 GiB. */
#define CORE_MAX_BLOCK ((uint64_t)1 << 34)

static PyObject *MoxiError;
/* One subclass for each class of error (moxi_status_class), but for the lack of
 * memory, which is a MemoryError. */
static struct {
    const char *kind, *name, *doc;
    PyObject *type;
} ERRORS[] = {
    {"invalid", "moxi.InvalidError", "A file that breaks a rule of the format, or is damaged.", NULL},
    {"unsupported", "moxi.UnsupportedError",
     "A file that uses something this version of the package does not know, which a newer one may.", NULL},
    {"limit", "moxi.LimitError", "Something that is too large to be read or written.", NULL},
    {"io", "moxi.FileError", "A file that cannot be read or written, when the system does not say why. It is an OSError, too.", NULL},
    {"usage", "moxi.UsageError", "An argument that is wrong, or content that cannot be stored.", NULL},
};
enum { N_ERRORS = sizeof ERRORS / sizeof ERRORS[0] };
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

/* Raises an exception with text that need not be complete UTF-8. */
static PyObject *core_raise(PyObject *type, const char *text)
{
    PyObject *s = PyUnicode_DecodeUTF8(text, (Py_ssize_t)strlen(text), "replace");
    if (s != NULL) {
        PyErr_SetObject(type, s);
        Py_DECREF(s);
    }
    return NULL;
}

/* The exception for a status code. */
static PyObject *core_type(int rc)
{
    const char *kind = moxi_status_class(rc);
    int i;
    for (i = 0; i < N_ERRORS; i++)
        if (strcmp(ERRORS[i].kind, kind) == 0) return ERRORS[i].type;
    return MoxiError;
}

static PyObject *core_error(const char *text) { return core_raise(core_type(MOXI_E_ARG), text); }

/* Raises the exception for a status code of the library. After MOXI_E_IO, errno
 * is the error of the operating system behind it, or 0; `path` is the file, or
 * NULL. */
static PyObject *core_status(int rc, const char *detail, PyObject *path)
{
    char msg[512];
    if (rc == MOXI_E_NOMEM) return PyErr_NoMemory();
    if (rc == MOXI_E_BUSY) { /* what the system calls it differs */
        PyObject *args = Py_BuildValue("(isO)", EAGAIN, detail != NULL ? detail : moxi_strerror(rc), path != NULL ? path : Py_None);
        if (args != NULL) PyErr_SetObject(PyExc_BlockingIOError, args);
        Py_XDECREF(args);
        return NULL;
    }
    if (rc == MOXI_E_IO && errno != 0) return PyErr_SetFromErrnoWithFilenameObject(PyExc_OSError, path);
    if ((rc == MOXI_E_ARG || rc == MOXI_E_RANGE) && detail != NULL && detail[0] != '\0') return core_error(detail);
    snprintf(msg, sizeof msg, "%s: %s", moxi_strerror(rc), detail != NULL ? detail : "");
    return core_raise(core_type(rc), msg);
}

/* ---- files ------------------------------------------------------------------ */

/* The name of a file as moxi.h wants it, in a new bytes object: UTF-8 on
 * Windows and the encoding of the file system elsewhere. */
static const char *core_path(PyObject *path, PyObject **bytes)
{
    char *name;
    *bytes = NULL;
#ifdef _WIN32
    if (!PyUnicode_Check(path)) PyErr_SetString(PyExc_TypeError, "the file name must be a str");
    else *bytes = PyUnicode_AsUTF8String(path);
#else
    if (!PyUnicode_FSConverter(path, bytes)) *bytes = NULL;
#endif
    if (*bytes == NULL) return NULL;
    if (PyBytes_AsStringAndSize(*bytes, &name, NULL) != 0) { /* a zero byte in the name */
        Py_CLEAR(*bytes);
        return NULL;
    }
    return name;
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
    int busy; /* a call that released the GIL is running */
} File;

static void file_release(File *f)
{
    if (f->file != NULL) moxi_close(f->file);
    f->file = NULL;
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
    else {
        errno = 0;
        return f;
    }
    return NULL;
}

static PyObject *file_open(PyObject *module, PyObject *path)
{
    moxi_open_options oo;
    char err[256] = "";
    PyObject *bytes;
    const char *name = core_path(path, &bytes);
    File *f;
    int rc;
    (void)module;
    if (name == NULL) return NULL;
    f = (File *)PyType_GenericAlloc((PyTypeObject *)FileType, 0);
    if (f == NULL) {
        Py_DECREF(bytes);
        return NULL;
    }
    memset(&oo, 0, sizeof oo);
    oo.allocator.alloc = core_alloc;
    oo.allocator.release = core_release;
    oo.max_block_size = CORE_MAX_BLOCK;
    oo.errbuf = err;
    oo.errbuf_size = sizeof err;
    f->busy = 1;
    errno = 0;
    Py_BEGIN_ALLOW_THREADS
    rc = moxi_open_path(name, &oo, &f->file);
    Py_END_ALLOW_THREADS
    f->busy = 0;
    if (rc != MOXI_OK) {
        f->file = NULL;
        core_status(rc, err, path);
        Py_DECREF(f);
        f = NULL;
    }
    Py_DECREF(bytes);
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
    if (rc != MOXI_OK) return core_status(rc, moxi_errmsg(f->file), NULL);
    Py_RETURN_NONE;
}

static PyObject *core_str(moxi_str s) { return PyUnicode_DecodeUTF8(s.len > 0 ? s.ptr : "", (Py_ssize_t)s.len, "strict"); }

/* ---- one tuple per record. "N" takes over the reference and passes on NULL. */

static PyObject *rec_axis(const moxi_file *f, uint32_t i)
{
    moxi_axis x;
    moxi_get_axis(f, i, &x);
    return Py_BuildValue("(NiIK)", core_str(x.name), (int)x.is_feature, x.ids_array, (unsigned long long)x.length);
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
    return Py_BuildValue("(NIIIIKKKiOOO)", core_str(x.name), x.row_axis, x.col_axis, x.row_map, x.col_map,
                         (unsigned long long)x.n_rows, (unsigned long long)x.n_cols, (unsigned long long)x.n_stored,
                         (int)x.elem_type, (x.flags & MOXI_MATRIX_SPARSE) != 0 ? Py_True : Py_False,
                         (x.flags & MOXI_MATRIX_IMPLICIT_MISSING) != 0 ? Py_True : Py_False, (x.flags & MOXI_MATRIX_SYMMETRIC) != 0 ? Py_True : Py_False);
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
        core_status(rc, moxi_errmsg(f->file), NULL);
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

/* The width of a number in memory; 0 for what is no number. */
static size_t type_width(int type)
{
    switch (type) {
    case MOXI_INT8: case MOXI_UINT8: return 1;
    case MOXI_INT16: case MOXI_UINT16: return 2;
    case MOXI_INT32: case MOXI_UINT32: case MOXI_FLOAT32: return 4;
    case MOXI_INT64: case MOXI_UINT64: case MOXI_FLOAT64: return 8;
    default: return 0;
    }
}

/* The arguments of the two functions below: (matrix, first row, number of rows,
 * type), where type 0 is the one of the matrix, and uint8 for bool. */
static File *matrix_args(PyObject *self, PyObject *args, unsigned int *no, unsigned long long *first, unsigned long long *n, int *type,
                         moxi_matrix *m)
{
    File *f = file_ready(self);
    if (f == NULL || !PyArg_ParseTuple(args, "IKKi", no, first, n, type)) return NULL;
    if (moxi_get_matrix(f->file, *no, m) != MOXI_OK) return (File *)core_error("there is no such matrix");
    if (*type == 0) *type = m->elem_type == MOXI_BOOL ? MOXI_UINT8 : m->elem_type;
    if (type_width(*type) == 0) return (File *)core_error("unknown type");
    return f;
}

/* Turns memory of the library into objects, in a tuple after the type. NULL
 * pointers become None. On failure all of it is freed. */
static PyObject *buffers(int type, void *const *ptr, const uint64_t *size, int n)
{
    PyObject *out = PyTuple_New(n + 1), *item = PyLong_FromLong(type);
    int i, bad = out == NULL || item == NULL;
    if (bad) Py_XDECREF(item);
    else PyTuple_SetItem(out, 0, item); /* takes over the item */
    for (i = 0; i < n; i++) {
        if (bad) {
            free(ptr[i]);
            continue;
        }
        if (ptr[i] == NULL) {
            Py_INCREF(Py_None);
            item = Py_None;
        } else {
            item = buffer_new(ptr[i], size[i]);
        }
        if (item == NULL) bad = 1;
        else PyTuple_SetItem(out, i + 1, item);
    }
    if (bad) Py_CLEAR(out);
    return out;
}

/* dense(matrix, first, n, type) -> (type, cells row by row, validity or None) */
static PyObject *file_dense(PyObject *self, PyObject *args)
{
    unsigned int no;
    unsigned long long first, n;
    int type, rc;
    moxi_matrix m;
    moxi_dense d;
    void *ptr[2];
    uint64_t size[2], cells;
    File *f = matrix_args(self, args, &no, &first, &n, &type, &m);
    if (f == NULL) return NULL;
    if (m.n_cols != 0 && n > (uint64_t)PY_SSIZE_T_MAX / 8 / m.n_cols)
        return core_raise(core_type(MOXI_E_LIMIT), "it is too large to hold as an ordinary array; read it with sparse=True");
    cells = n * m.n_cols;
    size[0] = cells * type_width(type);
    size[1] = cells / 8 + (cells % 8 != 0);
    memset(&d, 0, sizeof d);
    d.type = (uint8_t)type;
    d.data = ptr[0] = malloc((size_t)size[0] + 1);
    d.validity = (uint8_t *)(ptr[1] = malloc((size_t)size[1] + 1));
    if (ptr[0] == NULL || ptr[1] == NULL) {
        free(ptr[0]);
        free(ptr[1]);
        return PyErr_NoMemory();
    }
    f->busy = 1;
    Py_BEGIN_ALLOW_THREADS
    rc = moxi_read_matrix_dense(f->file, no, first, n, &d);
    Py_END_ALLOW_THREADS
    f->busy = 0;
    if (rc != MOXI_OK || d.n_missing == 0) {
        free(ptr[1]);
        ptr[1] = NULL;
    }
    if (rc != MOXI_OK) {
        free(ptr[0]);
        return core_status(rc, moxi_errmsg(f->file), NULL);
    }
    return buffers(type, ptr, size, 2);
}

/* sparse(matrix, first, n, type) -> (type, offsets as uint64, column numbers as
 * uint32, values, validity or None), in compressed rows. In a matrix of implicit
 * missing, a cell that is not listed is missing, and all that are listed are valid */
static PyObject *file_sparse(PyObject *self, PyObject *args)
{
    unsigned int no;
    unsigned long long first, n;
    int type, rc;
    moxi_matrix m;
    moxi_sparse s;
    void *ptr[4];
    uint64_t size[4];
    File *f = matrix_args(self, args, &no, &first, &n, &type, &m);
    if (f == NULL) return NULL;
    memset(&s, 0, sizeof s);
    s.type = (uint8_t)type;
    f->busy = 1;
    Py_BEGIN_ALLOW_THREADS
    rc = moxi_read_matrix_sparse(f->file, no, first, n, &s);
    Py_END_ALLOW_THREADS
    f->busy = 0;
    if (rc != MOXI_OK) return core_status(rc, moxi_errmsg(f->file), NULL);
    ptr[0] = s.offsets;
    ptr[1] = s.indices;
    ptr[2] = s.values;
    ptr[3] = s.validity;
    size[0] = (s.n_rows + 1) * 8;
    size[1] = s.n_entries * 4;
    size[2] = s.n_entries * type_width(type);
    size[3] = s.n_entries / 8 + (s.n_entries % 8 != 0);
    return buffers(type, ptr, size, 4);
}

static PyMethodDef file_methods[] = {
    {"close", file_close, METH_NOARGS, "Closes the file. Arrays that were read stay."},
    {"validate", file_validate, METH_NOARGS, "Checks every rule of the format and the hash."},
    {"directory", file_directory, METH_NOARGS, "All records but those of arrays, as a dict."},
    {"array_info", file_array_info, METH_O, "The record of one array."},
    {"array", file_array, METH_O, "Decodes one array."},
    {"strings", file_strings, METH_O, "Decodes one string array into a list."},
    {"dense", file_dense, METH_VARARGS, "Reads rows of a matrix."},
    {"sparse", file_sparse, METH_VARARGS, "Reads rows of a matrix in compressed form."},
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
    PyObject *path; /* for messages */
    int busy;
} Writer;

static void writer_release(Writer *w)
{
    if (w->w != NULL) moxi_writer_close(w->w);
    w->w = NULL;
    Py_CLEAR(w->path);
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
    else {
        errno = 0;
        return w;
    }
    return NULL;
}

static PyObject *writer_fail(Writer *w, int rc) { return core_status(rc, moxi_writer_errmsg(w->w), w->path); }

/* writer_open(path, level, validate, chunk_entries, lock); level 0 writes
 * without compression. With `lock`, a file at which another writer is raises a
 * BlockingIOError: waiting is done in Python, where it can be interrupted. */
static PyObject *writer_open(PyObject *module, PyObject *args)
{
    PyObject *path, *bytes;
    const char *name;
    int level, validate, lock, rc;
    unsigned long long chunk_entries;
    char err[300] = "";
    moxi_writer_options o;
    Writer *w;
    (void)module;
    if (!PyArg_ParseTuple(args, "OipKp:open_writer", &path, &level, &validate, &chunk_entries, &lock)) return NULL;
    name = core_path(path, &bytes);
    if (name == NULL) return NULL;
    w = (Writer *)PyType_GenericAlloc((PyTypeObject *)WriterType, 0);
    if (w == NULL) {
        Py_DECREF(bytes);
        return NULL;
    }
    Py_INCREF(path);
    w->path = path;
    moxi_writer_options_init(&o);
    o.allocator.alloc = core_alloc;
    o.allocator.release = core_release;
    if (level == 0) o.codec = MOXI_CODEC_NONE;
    else o.level = level;
    o.validate = validate;
    o.lock = lock ? MOXI_LOCK_TRY : MOXI_LOCK_NONE;
    o.chunk_entries = chunk_entries;
    o.errbuf = err;
    o.errbuf_size = sizeof err;
    errno = 0;
    rc = moxi_writer_open_path(name, &o, &w->w);
    if (rc != MOXI_OK) {
        w->w = NULL;
        core_status(rc, err, path);
        Py_DECREF(w);
        w = NULL;
    }
    Py_DECREF(bytes);
    return (PyObject *)w;
}

/* dataset_open(path): a writer that makes a dataset in memory. The path is for messages. */
static PyObject *dataset_open(PyObject *module, PyObject *path)
{
    moxi_writer_options o;
    Writer *w = (Writer *)PyType_GenericAlloc((PyTypeObject *)WriterType, 0);
    int rc;
    (void)module;
    if (w == NULL) return NULL;
    Py_INCREF(path);
    w->path = path;
    moxi_writer_options_init(&o);
    o.allocator.alloc = core_alloc;
    o.allocator.release = core_release;
    rc = moxi_writer_open_dataset(&o, &w->w);
    if (rc != MOXI_OK) {
        w->w = NULL;
        core_status(rc, moxi_strerror(rc), path);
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

/* Gets a contiguous buffer of exactly `size` bytes, aligned for `width`. */
static int get_buffer(PyObject *obj, Py_buffer *view, uint64_t size, size_t width)
{
    if (PyObject_GetBuffer(obj, view, PyBUF_SIMPLE) != 0) return -1;
    if ((uint64_t)view->len == size && (uintptr_t)view->buf % width == 0) return 0;
    PyBuffer_Release(view);
    core_error("a buffer has the wrong size or alignment");
    return -1;
}

/* Numbers in the memory of Python objects, as the library takes them. */
typedef struct {
    moxi_values v;
    Py_buffer data, valid;
    int have_data, have_valid;
} Numbers;

static void numbers_release(Numbers *x)
{
    if (x->have_data) PyBuffer_Release(&x->data);
    if (x->have_valid) PyBuffer_Release(&x->valid);
    x->have_data = x->have_valid = 0;
}

/* data has n numbers of a type, int8 to float64. store is what to store them as,
 * see moxi_values. validity is a bitmap or None. */
static int numbers_get(Numbers *x, PyObject *data, int type, int store, unsigned long long n, PyObject *validity)
{
    size_t width = type_width(type);
    memset(x, 0, sizeof *x);
    if (width == 0 || store < 0 || store > 255) {
        core_error("unknown type");
        return -1;
    }
    if (n >= (unsigned long long)PY_SSIZE_T_MAX / 8) {
        core_error("the array is too long");
        return -1;
    }
    if (get_buffer(data, &x->data, n * width, width) < 0) return -1;
    x->have_data = 1;
    if (validity != Py_None) {
        if (get_buffer(validity, &x->valid, n / 8 + (n % 8 != 0), 1) < 0) {
            numbers_release(x);
            return -1;
        }
        x->have_valid = 1;
        x->v.validity = (const uint8_t *)x->valid.buf;
    }
    x->v.data = x->data.buf;
    x->v.type = (uint8_t)type;
    x->v.store = (uint8_t)store;
    return 0;
}

/* stored_type(data, type, store, n) -> the type that the library would store
 * numbers in, or None when `store` cannot hold them all */
static PyObject *core_stored_type(PyObject *module, PyObject *args)
{
    PyObject *data;
    int type, store, rc;
    unsigned long long n;
    uint8_t found = 0;
    Numbers x;
    (void)module;
    if (!PyArg_ParseTuple(args, "OiiK:stored_type", &data, &type, &store, &n) || numbers_get(&x, data, type, store, n, Py_None) < 0) return NULL;
    rc = moxi_stored_type(&x.v, n, &found);
    numbers_release(&x);
    if (rc == MOXI_E_ARG) return core_error("unknown type");
    if (rc != MOXI_OK) Py_RETURN_NONE;
    return PyLong_FromLong(found);
}

/* key_type(owner_type, key) -> what the format wants the value of a key to be, or
 * None when it does not register it */
static PyObject *core_key_type(PyObject *module, PyObject *args)
{
    const moxi_key *known;
    const char *key;
    Py_ssize_t len;
    int owner_type;
    (void)module;
    if (!PyArg_ParseTuple(args, "is#:key_type", &owner_type, &key, &len)) return NULL;
    known = moxi_key_info((uint8_t)owner_type, key, (size_t)len);
    if (known == NULL) Py_RETURN_NONE;
    return PyUnicode_FromString(known->type);
}

/* check_tree(parents as uint32, n_tips): raises an error for what is no tree */
static PyObject *core_check_tree(PyObject *module, PyObject *args)
{
    PyObject *parent;
    unsigned long long n_tips;
    Py_buffer b;
    char msg[256];
    int rc;
    (void)module;
    if (!PyArg_ParseTuple(args, "OK:check_tree", &parent, &n_tips)) return NULL;
    if (PyObject_GetBuffer(parent, &b, PyBUF_SIMPLE) != 0) return NULL;
    if ((uintptr_t)b.buf % 4 != 0) {
        PyBuffer_Release(&b);
        return core_error("a buffer has the wrong size or alignment");
    }
    rc = moxi_check_tree((const uint32_t *)b.buf, (uint64_t)b.len / 4, n_tips, msg, sizeof msg);
    PyBuffer_Release(&b);
    if (rc == MOXI_E_NOMEM) return PyErr_NoMemory();
    if (rc != MOXI_OK) return core_raise(core_type(rc), msg);
    Py_RETURN_NONE;
}

static PyObject *writer_result(Writer *w, int rc, const uint32_t *no);

/* The strings of a list, as long as the list lives and does not change; NULL for None. On
 * failure *ok is 0 and an exception is set. */
static const char **core_texts(PyObject *list, uint32_t *n, int *ok)
{
    const char **out;
    Py_ssize_t i;
    if (list == Py_None) return NULL;
    *ok = 0;
    if (!PyList_Check(list) || (unsigned long long)PyList_Size(list) > UINT32_MAX) {
        PyErr_SetString(PyExc_TypeError, "a list of str is needed");
        return NULL;
    }
    *n = (uint32_t)PyList_Size(list);
    out = PyMem_Malloc(((size_t)*n + 1) * sizeof *out); /* not NULL, also for none */
    if (out == NULL) {
        PyErr_NoMemory();
        return NULL;
    }
    for (i = 0; i < PyList_Size(list); i++) {
        Py_ssize_t len;
        out[i] = PyUnicode_AsUTF8AndSize(PyList_GetItem(list, i), &len);
        if (out[i] != NULL && strlen(out[i]) != (size_t)len) {
            PyErr_SetString(PyExc_ValueError, "embedded null character");
            out[i] = NULL;
        }
        if (out[i] == NULL) {
            PyMem_Free((void *)out);
            return NULL;
        }
    }
    *ok = 1;
    return out;
}

/* add_file(path, time, tool, version, action, parameters, citations, inputs, environment,
 * duration): all of a file, with one more row in its history. The last four can be None. */
static PyObject *writer_add_file(PyObject *self, PyObject *args)
{
    Writer *w;
    PyObject *path, *bytes, *citations, *inputs, *duration;
    const char *name, **cited, **read;
    long long time;
    int64_t when;
    double seconds;
    moxi_step step;
    int rc, ok = 1;
    memset(&step, 0, sizeof step);
    if (!PyArg_ParseTuple(args, "OLssssOOzO:add_file", &path, &time, &step.tool, &step.version, &step.action, &step.parameters, &citations, &inputs,
                          &step.environment, &duration)) return NULL;
    if (duration != Py_None) {
        seconds = PyFloat_AsDouble(duration);
        if (seconds == -1.0 && PyErr_Occurred()) return NULL;
        step.duration = &seconds;
    }
    if ((w = writer_ready(self)) == NULL) return NULL;
    cited = core_texts(citations, &step.n_citations, &ok);
    read = ok ? core_texts(inputs, &step.n_inputs, &ok) : NULL;
    if (!ok || (name = core_path(path, &bytes)) == NULL) {
        PyMem_Free((void *)cited);
        PyMem_Free((void *)read);
        return NULL;
    }
    step.citations = cited;
    step.inputs = read;
    when = (int64_t)time;
    step.time = &when;
    w->busy = 1;
    Py_BEGIN_ALLOW_THREADS
    rc = moxi_add_file(w->w, name, &step);
    Py_END_ALLOW_THREADS
    w->busy = 0;
    Py_DECREF(bytes);
    PyMem_Free((void *)cited);
    PyMem_Free((void *)read);
    if (rc != MOXI_OK) return writer_fail(w, rc);
    Py_RETURN_NONE;
}

/* link_field(field, axis): a field of text or an enum becomes a ref */
static PyObject *writer_link_field(PyObject *self, PyObject *args)
{
    Writer *w;
    unsigned int field, axis;
    int rc;
    if (!PyArg_ParseTuple(args, "II:link_field", &field, &axis)) return NULL;
    if ((w = writer_ready(self)) == NULL) return NULL;
    rc = moxi_link_field(w->w, field, axis);
    if (rc != MOXI_OK) return writer_fail(w, rc);
    Py_RETURN_NONE;
}

/* add_dataset(writer, no_default): completes the dataset that the other writer makes, and adds all
 * of it, or all but the attribute `default` */
static PyObject *writer_add_dataset(PyObject *self, PyObject *args)
{
    Writer *w, *m;
    PyObject *other;
    moxi_file *d = NULL;
    moxi_change change;
    moxi_object old;
    int rc, no_default;
    if (!PyArg_ParseTuple(args, "Op:add_dataset", &other, &no_default)) return NULL;
    if (!PyObject_TypeCheck(other, (PyTypeObject *)WriterType)) {
        PyErr_SetString(PyExc_TypeError, "a writer is needed");
        return NULL;
    }
    if ((w = writer_ready(self)) == NULL || (m = writer_ready(other)) == NULL) return NULL;
    rc = moxi_writer_finish_dataset(m->w, &d);
    if (rc != MOXI_OK) return writer_fail(m, rc);
    memset(&change, 0, sizeof change);
    old.kind = MOXI_ATTRIBUTE;
    old.number = moxi_find_attr(d, MOXI_OWNER_FILE, 0, "default", 7);
    change.drop = &old;
    change.n_drop = no_default && old.number != MOXI_NONE;
    w->busy = 1;
    Py_BEGIN_ALLOW_THREADS
    rc = moxi_add_dataset(w->w, d, &change);
    moxi_close(d);
    Py_END_ALLOW_THREADS
    w->busy = 0;
    if (rc != MOXI_OK) return writer_fail(w, rc);
    Py_RETURN_NONE;
}

/* add_values(data, type, store, n, validity, logical, axis) -> array number */
static PyObject *writer_add_values(PyObject *self, PyObject *args)
{
    Writer *w;
    PyObject *data, *validity;
    int type, store, logical, rc;
    unsigned int axis;
    unsigned long long n;
    uint32_t no = MOXI_NONE;
    Numbers x;
    if (!PyArg_ParseTuple(args, "OiiKOiI:add_values", &data, &type, &store, &n, &validity, &logical, &axis)) return NULL;
    if ((w = writer_ready(self)) == NULL || numbers_get(&x, data, type, store, n, validity) < 0) return NULL;
    w->busy = 1;
    Py_BEGIN_ALLOW_THREADS
    rc = moxi_add_values(w->w, &x.v, n, (uint8_t)logical, axis, &no);
    Py_END_ALLOW_THREADS
    w->busy = 0;
    numbers_release(&x);
    return writer_result(w, rc, &no);
}

/* add_enum(codes, type, store, n, validity, levels, ordered) -> array number */
static PyObject *writer_add_enum(PyObject *self, PyObject *args)
{
    Writer *w;
    PyObject *data, *validity;
    int type, store, ordered, rc;
    unsigned int levels;
    unsigned long long n;
    uint32_t no = MOXI_NONE;
    Numbers x;
    if (!PyArg_ParseTuple(args, "OiiKOIp:add_enum", &data, &type, &store, &n, &validity, &levels, &ordered)) return NULL;
    if ((w = writer_ready(self)) == NULL || numbers_get(&x, data, type, store, n, validity) < 0) return NULL;
    w->busy = 1;
    Py_BEGIN_ALLOW_THREADS
    rc = moxi_add_enum(w->w, &x.v, n, levels, ordered, &no);
    Py_END_ALLOW_THREADS
    w->busy = 0;
    numbers_release(&x);
    return writer_result(w, rc, &no);
}

/* add_list(offsets as uint64, n, validity, child) -> array number */
static PyObject *writer_add_list(PyObject *self, PyObject *args)
{
    Writer *w;
    PyObject *offsets, *validity;
    unsigned int child;
    unsigned long long n;
    int rc;
    uint32_t no = MOXI_NONE;
    moxi_array_spec s;
    Numbers x;
    if (!PyArg_ParseTuple(args, "OKOI:add_list", &offsets, &n, &validity, &child)) return NULL;
    if ((w = writer_ready(self)) == NULL || numbers_get(&x, offsets, MOXI_UINT64, 0, n + 1, Py_None) < 0) return NULL;
    memset(&s, 0, sizeof s);
    if (validity != Py_None) {
        if (get_buffer(validity, &x.valid, n / 8 + (n % 8 != 0), 1) < 0) {
            numbers_release(&x);
            return NULL;
        }
        x.have_valid = 1;
        s.validity = (const uint8_t *)x.valid.buf;
    }
    s.type = MOXI_LIST;
    s.child_array = child;
    s.length = n;
    s.data = x.v.data;
    rc = moxi_add_array(w->w, &s, &no);
    numbers_release(&x);
    return writer_result(w, rc, &no);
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

/* The result of adding something. `no` is a pointer, since the call that sets
 * it may be an argument next to it. */
static PyObject *writer_result(Writer *w, int rc, const uint32_t *no)
{
    if (rc != MOXI_OK) return writer_fail(w, rc);
    if (no != NULL) return PyLong_FromUnsignedLong(*no);
    Py_RETURN_NONE;
}

/* add_axis(name, feature, ids_array) -> axis number */
static PyObject *writer_add_axis(PyObject *self, PyObject *args)
{
    Writer *w;
    const char *name;
    Py_ssize_t len;
    int feature;
    unsigned int ids;
    uint32_t no = MOXI_NONE;
    if (!PyArg_ParseTuple(args, "s#pI:add_axis", &name, &len, &feature, &ids)) return NULL;
    if ((w = writer_ready(self)) == NULL) return NULL;
    return writer_result(w, moxi_add_axis(w->w, name, (size_t)len, feature, ids, &no), &no);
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

/* add_matrix(name, row_axis, col_axis, row_map, col_map, n_rows, n_cols, symmetric,
 *            cells, type, store, n, validity, by_column,
 *            offsets, indices, index_type) -> matrix number
 *
 * cells are n numbers: n_rows * n_cols of them, or with offsets, which can be None,
 * those of compressed rows. */
static PyObject *writer_add_matrix(PyObject *self, PyObject *args)
{
    Writer *w;
    Py_ssize_t len;
    unsigned int row_axis, col_axis, row_map, col_map;
    unsigned long long n_rows, n_cols, n;
    PyObject *data, *validity, *offsets, *indices, *out = NULL;
    int type, store, index_type, by_column, rc, have_offsets = 0, have_indices = 0;
    Py_buffer ob, ib;
    uint32_t no = MOXI_NONE;
    moxi_matrix_spec m;
    moxi_cells c;
    Numbers x;
    memset(&m, 0, sizeof m);
    memset(&c, 0, sizeof c);
    if (!PyArg_ParseTuple(args, "s#IIIIKKppOiiKOpOOi:add_matrix", &m.name, &len, &row_axis, &col_axis, &row_map, &col_map, &n_rows, &n_cols,
                          &m.symmetric, &c.unlisted_missing, &data, &type, &store, &n, &validity, &by_column, &offsets, &indices, &index_type))
        return NULL;
    if ((w = writer_ready(self)) == NULL || numbers_get(&x, data, type, store, n, validity) < 0) return NULL;
    m.name_len = (size_t)len;
    m.row_axis = row_axis;
    m.col_axis = col_axis;
    m.row_map = row_map;
    m.col_map = col_map;
    m.n_rows = n_rows;
    m.n_cols = n_cols;
    c.values = x.v;
    c.by_column = by_column;
    if (offsets != Py_None) {
        const uint64_t width = type_width(index_type);
        if (width == 0 || n_rows >= (unsigned long long)PY_SSIZE_T_MAX / 8) {
            core_error("unknown type");
            goto done;
        }
        if (get_buffer(offsets, &ob, (n_rows + 1) * width, (size_t)width) < 0) goto done;
        have_offsets = 1;
        if (get_buffer(indices, &ib, n * width, (size_t)width) < 0) goto done;
        have_indices = 1;
        c.offsets = ob.buf;
        c.indices = ib.buf;
        c.offsets_type = c.indices_type = (uint8_t)index_type;
        c.n_entries = n;
    } else if (n_cols != 0 ? n % n_cols != 0 || n / n_cols != n_rows : n != 0) {
        core_error("a buffer has the wrong size or alignment");
        goto done;
    }
    w->busy = 1;
    Py_BEGIN_ALLOW_THREADS
    rc = moxi_write_matrix(w->w, &m, &c, &no);
    Py_END_ALLOW_THREADS
    w->busy = 0;
    out = writer_result(w, rc, &no);
done:
    if (have_offsets) PyBuffer_Release(&ob);
    if (have_indices) PyBuffer_Release(&ib);
    numbers_release(&x);
    return out;
}

/* finish(file_written, file_writer) -> the hash as text. Closes the file. */
static PyObject *writer_finish(PyObject *self, PyObject *args)
{
    Writer *w;
    long long written;
    const char *program;
    uint8_t sha[32];
    char text[65];
    int rc;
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
    writer_release(w);
    moxi_sha256_text(sha, text);
    return PyUnicode_FromString(text);
}

static PyMethodDef writer_methods[] = {
    {"close", writer_close, METH_NOARGS, "Closes the writer. An unfinished file is removed."},
    {"add_file", writer_add_file, METH_VARARGS, "Adds all of a file, and a row to its history."},
    {"link_field", writer_link_field, METH_VARARGS, "Turns a field of text into a ref, in a dataset."},
    {"add_dataset", writer_add_dataset, METH_VARARGS, "Adds all of the dataset that another writer makes."},
    {"add_values", writer_add_values, METH_VARARGS, "Adds an array of numbers."},
    {"add_enum", writer_add_enum, METH_VARARGS, "Adds an array of codes into levels."},
    {"add_list", writer_add_list, METH_VARARGS, "Adds an array of lists."},
    {"add_strings", writer_add_strings, METH_O, "Adds an array of str or None."},
    {"add_axis", writer_add_axis, METH_VARARGS, "Adds an axis."},
    {"add_field", writer_add_field, METH_VARARGS, "Adds a field."},
    {"add_attr", writer_add_attr, METH_VARARGS, "Adds an attribute."},
    {"add_tree", writer_add_tree, METH_VARARGS, "Adds a tree."},
    {"add_hierarchy", writer_add_hierarchy, METH_VARARGS, "Adds a hierarchy."},
    {"add_matrix", writer_add_matrix, METH_VARARGS, "Adds a whole matrix."},
    {"finish", writer_finish, METH_VARARGS, "Completes the file, checks it if asked to, and gives it its name."},
    {NULL, NULL, 0, NULL},
};

static PyType_Slot writer_slots[] = {
    {Py_tp_doc, "A moxi file that is being written."},
    {Py_tp_dealloc, writer_dealloc},
    {Py_tp_methods, writer_methods},
    {0, NULL},
};

static PyType_Spec writer_spec = {"moxi._core.Writer", sizeof(Writer), 0, Py_TPFLAGS_DEFAULT, writer_slots};

/* ---- Newick text ------------------------------------------------------------------- */

/* A sequence of str or None as the library wants it. The tuple keeps the strings, and so their
 * UTF-8, alive. Returns NULL with an exception set; free() and Py_DECREF let go. */
static moxi_str *strs_get(PyObject *from, PyObject **items, uint64_t *n)
{
    moxi_str *out;
    Py_ssize_t i, size;
    *items = PySequence_Tuple(from);
    if (*items == NULL) return NULL;
    size = PyTuple_Size(*items);
    out = (moxi_str *)calloc((size_t)size + 1, sizeof *out);
    if (out == NULL) PyErr_NoMemory();
    for (i = 0; out != NULL && i < size; i++) {
        PyObject *s = PyTuple_GetItem(*items, i); /* borrowed */
        Py_ssize_t len = 0;
        if (s == Py_None) continue;
        out[i].ptr = PyUnicode_AsUTF8AndSize(s, &len);
        if (out[i].ptr != NULL && (uint64_t)len >= MOXI_NONE) core_error("a name is too long");
        if (PyErr_Occurred()) {
            free(out);
            out = NULL;
            break;
        }
        out[i].len = (uint32_t)len;
    }
    if (out == NULL) Py_CLEAR(*items);
    *n = (uint64_t)size;
    return out;
}

static PyObject *strs_make(const moxi_str *s, uint64_t n)
{
    PyObject *out = PyTuple_New((Py_ssize_t)n);
    uint64_t i;
    for (i = 0; out != NULL && i < n; i++) {
        PyObject *item = s[i].ptr != NULL ? core_str(s[i]) : (Py_INCREF(Py_None), Py_None);
        if (item == NULL || PyTuple_SetItem(out, (Py_ssize_t)i, item) != 0) Py_CLEAR(out);
    }
    return out;
}

/* Bytes, or None for NULL. */
static PyObject *bytes_make(const void *p, uint64_t size)
{
    if (p == NULL) Py_RETURN_NONE;
    return PyBytes_FromStringAndSize((const char *)p, (Py_ssize_t)size);
}

static PyObject *str_or_none(moxi_str s)
{
    if (s.ptr == NULL) Py_RETURN_NONE;
    return core_str(s);
}

/* read_newick(text, ids or None, how, node_labels) -> (message, n_with_blanks) when a tip is not on the
 * axis, and otherwise (None, tips, rooted, parent, length, has_length, label, support, has_support,
 * odd_number, with_blanks): the numbers as bytes, and None for what the tree does not have */
static PyObject *core_read_newick(PyObject *module, PyObject *args)
{
    PyObject *ids, *items = NULL, *out = NULL;
    const char *text;
    Py_ssize_t len;
    int how, rc;
    uint64_t n = 0, m;
    char msg[400] = "";
    moxi_newick_options o;
    moxi_newick read, placed;
    const moxi_newick *t = &read;
    moxi_tips tips;
    moxi_str *names = NULL;
    (void)module;
    memset(&o, 0, sizeof o);
    memset(&read, 0, sizeof read);
    memset(&placed, 0, sizeof placed);
    memset(&tips, 0, sizeof tips);
    if (!PyArg_ParseTuple(args, "s#Oii:read_newick", &text, &len, &ids, &how, &o.node_labels)) return NULL;
    if (ids != Py_None && (names = strs_get(ids, &items, &n)) == NULL) return NULL;
    o.errbuf = msg;
    o.errbuf_size = sizeof msg;
    Py_BEGIN_ALLOW_THREADS
    rc = moxi_read_newick(text, (size_t)len, &o, &read);
    if (rc == MOXI_OK && names != NULL) {
        rc = moxi_place_tips(&read, names, n, how, &placed, &tips, msg, sizeof msg);
        t = &placed;
    }
    Py_END_ALLOW_THREADS
    if (rc == MOXI_E_NOMEM) {
        PyErr_NoMemory();
    } else if (rc == MOXI_E_ARG && tips.n_unknown > 0) {
        out = Py_BuildValue("sK", msg, (unsigned long long)tips.n_with_blanks);
    } else if (rc != MOXI_OK) {
        core_error(msg);
    } else {
        m = t->n_nodes - t->n_tips;
        out = Py_BuildValue("ONiNNNNNNNN", Py_None, strs_make(t->tip, t->n_tips), t->rooted, bytes_make(t->parent, t->n_nodes * 4), bytes_make(t->length, t->n_nodes * 8),
                            bytes_make(t->length != NULL ? t->has_length : NULL, (t->n_nodes + 7) / 8), t->label != NULL ? strs_make(t->label, m) : bytes_make(NULL, 0),
                            bytes_make(t->support, m * 8), bytes_make(t->support != NULL ? t->has_support : NULL, (m + 7) / 8), str_or_none(read.odd_number), str_or_none(tips.with_blanks));
    }
    moxi_free_newick(&placed);
    moxi_free_newick(&read);
    free(names);
    Py_XDECREF(items);
    return out;
}

typedef struct {
    char *p;
    size_t n, cap;
} Text;

static int text_put(void *ctx, const void *p, size_t n)
{
    Text *t = (Text *)ctx;
    if (t->cap - t->n < n) {
        const size_t cap = 2 * t->cap + n + 4096;
        char *q = (char *)realloc(t->p, cap);
        if (q == NULL) return 1;
        t->p = q;
        t->cap = cap;
    }
    memcpy(t->p + t->n, p, n);
    t->n += n;
    return 0;
}

/* Part of a tree: a buffer of `size` bytes, or None. Returns -1 with an exception set. */
static int part_get(PyObject *from, Py_buffer *b, uint64_t size, size_t align, const void **out)
{
    *out = NULL;
    memset(b, 0, sizeof *b);
    if (from == Py_None) return 0;
    if (PyObject_GetBuffer(from, b, PyBUF_SIMPLE) != 0) return -1;
    if ((uint64_t)b->len == size && (uintptr_t)b->buf % align == 0) {
        *out = b->buf;
        return 0;
    }
    core_error("a part of a tree has the wrong size");
    return -1;
}

/* write_newick(ids, rooted, parent as uint32, length, has_length, label, support, has_support) -> text. The numbers are
 * float64, and the other two bitmaps; None: the tree has no such thing, or no node lacks one */
static PyObject *core_write_newick(PyObject *module, PyObject *args)
{
    PyObject *ids, *label, *part[5], *tip_items = NULL, *label_items = NULL, *out = NULL;
    Py_buffer b[5];
    const void *p[5];
    moxi_newick t;
    moxi_sink sink;
    Text text = {NULL, 0, 0};
    uint64_t m = 0, n_label = 0;
    char msg[256] = "";
    int i, rc;
    (void)module;
    memset(&t, 0, sizeof t);
    memset(b, 0, sizeof b);
    if (!PyArg_ParseTuple(args, "OpOOOOOO:write_newick", &ids, &t.rooted, &part[0], &part[1], &part[2], &label, &part[3], &part[4])) return NULL;
    if ((t.tip = strs_get(ids, &tip_items, &t.n_tips)) == NULL) return NULL;
    if (label != Py_None && (t.label = strs_get(label, &label_items, &n_label)) == NULL) goto done;
    if (PyObject_GetBuffer(part[0], &b[0], PyBUF_SIMPLE) != 0) goto done;
    p[0] = b[0].buf;
    t.n_nodes = (uint64_t)b[0].len / 4;
    if (t.n_nodes < t.n_tips || (uintptr_t)p[0] % 4 != 0 || (t.label != NULL && n_label != t.n_nodes - t.n_tips)) {
        core_error("a part of a tree has the wrong size");
        goto done;
    }
    m = t.n_nodes - t.n_tips;
    if (part_get(part[1], &b[1], t.n_nodes * 8, 8, &p[1]) < 0 || part_get(part[2], &b[2], (t.n_nodes + 7) / 8, 1, &p[2]) < 0 || part_get(part[3], &b[3], m * 8, 8, &p[3]) < 0 ||
        part_get(part[4], &b[4], (m + 7) / 8, 1, &p[4]) < 0)
        goto done;
    /* (moxi_write_newick changes nothing in the tree) */
    t.parent = (uint32_t *)(uintptr_t)p[0];
    t.length = (double *)(uintptr_t)p[1];
    t.has_length = (uint8_t *)(uintptr_t)p[2];
    t.support = (double *)(uintptr_t)p[3];
    t.has_support = (uint8_t *)(uintptr_t)p[4];
    sink.write = text_put;
    sink.ctx = &text;
    Py_BEGIN_ALLOW_THREADS
    rc = moxi_write_newick(&t, &sink, msg, sizeof msg);
    Py_END_ALLOW_THREADS
    if (rc == MOXI_OK) out = PyUnicode_DecodeUTF8(text.p, (Py_ssize_t)text.n, "strict");
    else if (rc == MOXI_E_NOMEM || rc == MOXI_E_IO) PyErr_NoMemory();
    else core_raise(core_type(rc), msg);
done:
    for (i = 0; i < 5; i++)
        if (b[i].obj != NULL) PyBuffer_Release(&b[i]);
    free(text.p);
    free(t.tip);
    free(t.label);
    Py_XDECREF(tip_items);
    Py_XDECREF(label_items);
    return out;
}

/* ---- module ------------------------------------------------------------------------ */

static PyMethodDef core_methods[] = {
    {"open_file", file_open, METH_O, "Opens a file for reading."},
    {"open_writer", writer_open, METH_VARARGS, "Starts a new file."},
    {"open_dataset", dataset_open, METH_O, "Starts a dataset in memory."},
    {"stored_type", core_stored_type, METH_VARARGS, "The type that numbers would be stored in."},
    {"key_type", core_key_type, METH_VARARGS, "The type that the format has for the key of an attribute."},
    {"check_tree", core_check_tree, METH_VARARGS, "Checks the parents of the nodes of a tree."},
    {"read_newick", core_read_newick, METH_VARARGS, "Reads a tree from Newick text."},
    {"write_newick", core_write_newick, METH_VARARGS, "Writes a tree as Newick text."},
    {NULL, NULL, 0, NULL},
};

static struct PyModuleDef core_module = {
    PyModuleDef_HEAD_INIT, "_core", "Private. The C library behind the package moxi.", -1, core_methods,
    NULL, NULL, NULL, NULL,
};

/* Makes the exceptions, once, and adds them to the module. */
static int add_errors(PyObject *m)
{
    int i;
    if (MoxiError == NULL)
        MoxiError = PyErr_NewExceptionWithDoc(
            "moxi.MoxiError", "Whatever the package moxi finds wrong with a file or with content. Its subclasses say what kind of error it is.",
            PyExc_ValueError, NULL);
    if (MoxiError == NULL) return -1;
    for (i = -1; i < N_ERRORS; i++) {
        PyObject *type = MoxiError;
        const char *name = "MoxiError";
        if (i >= 0) {
            if (ERRORS[i].type == NULL) {
                PyObject *bases = strcmp(ERRORS[i].kind, "io") == 0 ? PyTuple_Pack(2, MoxiError, PyExc_OSError) : PyTuple_Pack(1, MoxiError);
                if (bases == NULL) return -1;
                ERRORS[i].type = PyErr_NewExceptionWithDoc(ERRORS[i].name, ERRORS[i].doc, bases, NULL);
                Py_DECREF(bases);
            }
            type = ERRORS[i].type;
            name = ERRORS[i].name + strlen("moxi.");
        }
        if (type == NULL) return -1;
        Py_INCREF(type);
        if (PyModule_AddObject(m, name, type) < 0) {
            Py_DECREF(type);
            return -1;
        }
    }
    return 0;
}

PyMODINIT_FUNC PyInit__core(void)
{
    PyObject *m = PyModule_Create(&core_module);
    if (m == NULL) return NULL;
    if (BufferType == NULL) BufferType = PyType_FromSpec(&buffer_spec);
    if (FileType == NULL) FileType = PyType_FromSpec(&file_spec);
    if (WriterType == NULL) WriterType = PyType_FromSpec(&writer_spec);
    if (BufferType == NULL || FileType == NULL || WriterType == NULL || add_errors(m) < 0) goto fail;
    if (PyModule_AddStringConstant(m, "LIBRARY_VERSION", MOXI_LIBRARY_VERSION) < 0) goto fail;
    return m;
fail:
    Py_DECREF(m);
    return NULL;
}
