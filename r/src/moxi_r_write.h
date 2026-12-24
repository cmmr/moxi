/* The .Call routines of moxi_r_write.c. */
#ifndef MOXI_R_WRITE_H
#define MOXI_R_WRITE_H

#include <Rinternals.h>

SEXP moxi_r_library_version(void);
SEXP moxi_r_writer_open(SEXP path, SEXP level, SEXP chunk_entries, SEXP any_key, SEXP validate);
SEXP moxi_r_writer_close(SEXP ptr);
SEXP moxi_r_writer_finish(SEXP ptr, SEXP written, SEXP program);
SEXP moxi_r_fits(SEXP x, SEXP type);
SEXP moxi_r_auto_type(SEXP x, SEXP whole);
SEXP moxi_r_as_float32(SEXP x);
SEXP moxi_r_add_array(SEXP ptr, SEXP x, SEXP type, SEXP logical, SEXP ordered, SEXP child, SEXP axis);
SEXP moxi_r_add_axis(SEXP ptr, SEXP name, SEXP role, SEXP ids);
SEXP moxi_r_add_field(SEXP ptr, SEXP owner_type, SEXP owner, SEXP name, SEXP array, SEXP reason);
SEXP moxi_r_add_attr(SEXP ptr, SEXP owner_type, SEXP owner, SEXP key, SEXP array, SEXP scalar);
SEXP moxi_r_add_tree(SEXP ptr, SEXP name, SEXP axis, SEXP rooted, SEXP n_nodes, SEXP arrays);
SEXP moxi_r_add_hierarchy(SEXP ptr, SEXP name, SEXP axis, SEXP fields, SEXP confidence);
SEXP moxi_r_add_matrix(SEXP ptr, SEXP name, SEXP axes, SEXP dim, SEXP symmetric, SEXP type, SEXP x, SEXP p, SEXP j);

#endif
