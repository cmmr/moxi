/* Registers the routines that R code calls. */
#define R_NO_REMAP

#include "moxi_r_write.h"

#include <R_ext/Rdynload.h>
#include <R_ext/Visibility.h>

/* moxi_r_read.c has no header, so that it can be copied on its own. */
SEXP moxi_r_directory(SEXP path, SEXP verify, SEXP arrays);
SEXP moxi_r_matrix(SEXP path, SEXP number, SEXP form);
SEXP moxi_r_validate(SEXP path);

#define ENTRY(name, n) {#name, (DL_FUNC)(void (*)(void))&name, n}

static const R_CallMethodDef call_methods[] = {
    ENTRY(moxi_r_directory, 3),
    ENTRY(moxi_r_matrix, 3),
    ENTRY(moxi_r_validate, 1),
    ENTRY(moxi_r_library_version, 0),
    ENTRY(moxi_r_writer_open, 5),
    ENTRY(moxi_r_writer_close, 1),
    ENTRY(moxi_r_writer_finish, 3),
    ENTRY(moxi_r_is_float32, 1),
    ENTRY(moxi_r_auto_type, 2),
    ENTRY(moxi_r_as_float32, 1),
    ENTRY(moxi_r_add_array, 7),
    ENTRY(moxi_r_add_axis, 4),
    ENTRY(moxi_r_add_field, 6),
    ENTRY(moxi_r_add_attr, 6),
    ENTRY(moxi_r_add_tree, 6),
    ENTRY(moxi_r_add_hierarchy, 5),
    ENTRY(moxi_r_add_matrix, 9),
    {NULL, NULL, 0}
};

void attribute_visible R_init_moxi(DllInfo *dll)
{
    R_registerRoutines(dll, NULL, call_methods, NULL, NULL);
    R_useDynamicSymbols(dll, FALSE);
    R_forceSymbols(dll, TRUE);
}
