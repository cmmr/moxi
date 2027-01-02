/* The .Call routines of moxi_r_write.c and moxi_r_newick.c. */
#ifndef MOXI_R_WRITE_H
#define MOXI_R_WRITE_H

#include <Rinternals.h>

/* In moxi_r_read.c: raises an R error with the class of a status. */
NORET void moxi_r_stop(int status, const char *message);

SEXP moxi_r_library_version(void);
SEXP moxi_r_writer_open(SEXP path, SEXP level, SEXP chunk_entries, SEXP validate, SEXP lock);
SEXP moxi_r_dataset_open(void);
SEXP moxi_r_writer_close(SEXP ptr);
SEXP moxi_r_writer_finish(SEXP ptr, SEXP written, SEXP program);
SEXP moxi_r_key_type(SEXP owner_type, SEXP key);
SEXP moxi_r_add_file(SEXP ptr, SEXP path, SEXP when, SEXP texts, SEXP details);
SEXP moxi_r_link_field(SEXP ptr, SEXP field, SEXP axis);
SEXP moxi_r_add_dataset(SEXP ptr, SEXP from, SEXP no_default);
SEXP moxi_r_can_store(SEXP x, SEXP store);
SEXP moxi_r_as_float32(SEXP x);
SEXP moxi_r_add_strings(SEXP ptr, SEXP x);
SEXP moxi_r_add_values(SEXP ptr, SEXP x, SEXP store, SEXP logical, SEXP axis);
SEXP moxi_r_add_enum(SEXP ptr, SEXP codes, SEXP levels, SEXP ordered);
SEXP moxi_r_add_list(SEXP ptr, SEXP lengths, SEXP child);
SEXP moxi_r_add_axis(SEXP ptr, SEXP name, SEXP feature, SEXP ids);
SEXP moxi_r_add_field(SEXP ptr, SEXP owner_type, SEXP owner, SEXP name, SEXP array, SEXP reason);
SEXP moxi_r_add_attr(SEXP ptr, SEXP owner_type, SEXP owner, SEXP key, SEXP array, SEXP scalar);
SEXP moxi_r_add_tree(SEXP ptr, SEXP name, SEXP axis, SEXP rooted, SEXP n_nodes, SEXP arrays);
SEXP moxi_r_add_hierarchy(SEXP ptr, SEXP name, SEXP axis, SEXP fields, SEXP confidence);
SEXP moxi_r_add_matrix(SEXP ptr, SEXP name, SEXP axes, SEXP dim, SEXP symmetric, SEXP unlisted, SEXP store, SEXP x, SEXP p, SEXP i);

/* moxi_r_newick.c */
SEXP moxi_r_read_newick(SEXP text, SEXP ids, SEXP how, SEXP node_labels);
SEXP moxi_r_write_newick(SEXP ids, SEXP rooted, SEXP parent, SEXP length, SEXP label, SEXP support);

#endif
