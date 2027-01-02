#' moxi: read and write multi-omics files
#'
#' A moxi file holds one multi-omics dataset in a single compressed binary
#' file: matrices over one set of samples, metadata for samples and features,
#' trees, taxonomies, the processing history and key-value attributes.
#'
#' @section Reading:
#' [moxi_read()] reads a whole file into an object of class `"moxi"`,
#' [moxi_info()] lists what is in a file, and [moxi_validate()] checks a file.
#' [moxi_matrix()], [moxi_fields()], [moxi_phylo()] and [moxi_hierarchy()]
#' take one thing out of an object.
#'
#' @section Writing:
#' [moxi_new()] builds an object from matrices, data frames and trees.
#' [moxi_add_axis()], [moxi_add_matrix()], [moxi_add_tree()] and
#' [moxi_add_hierarchy()] add to one. [moxi_write()] writes it.
#'
#' @section Related tables:
#' What is known of a subject does not come one row for each sample: facts that do not
#' change, readings at their own times, and medications, of which a subject has many or
#' none. Each kind of thing is an axis with its fields ([moxi_add_axis()]), which need not
#' be a side of a matrix. Columns that refer to the entries of another axis ([moxi_ref()]
#' and [moxi_add_ref()]) tie the tables together.
#'
#' @section The "moxi" object:
#' A list with class `"moxi"`. Its parts can be read and changed like those of
#' any list; [moxi_write()] checks the result.
#'
#' \describe{
#'   \item{`version`}{Version of the file format, such as `"0.3"`.}
#'   \item{`sha256`}{Hash of the file the object was read from, as 64
#'     hexadecimal digits. `NULL` for an object that was not read from a file.
#'     Changing the object does not change it.}
#'   \item{`attributes`}{Attributes of the file: a named list. See
#'     *Attributes* below.}
#'   \item{`axes`}{A named list. Each axis is an ordered set of identifiers.
#'     The first one holds the samples. An axis is a list of
#'     `feature` (`TRUE` when the entries are features, which is what was
#'     measured in the samples, such as taxa, genes or metabolites),
#'     `fields` (a data frame with the metadata, one row per entry; **the
#'     identifiers are its row names**),
#'     `field_info` (see *Fields*) and `attributes`.}
#'   \item{`matrices`}{A named list. Each matrix is a list of
#'     `row_axis` and `col_axis` (names of axes),
#'     `values` (a matrix; rows are entries of `row_axis`, so samples in the
#'     usual case; its dimnames say which entries it covers, in which order),
#'     `type` (`"integer"` for integers in a matrix of doubles, `"float32"`, or
#'     `NULL`; see [moxi_add_matrix()]), `symmetric`, `implicit` (what the cells
#'     without an entry are when `values` is a sparse matrix, `"zero"` or `"missing"`;
#'     see *Sparse matrices* in [moxi_add_matrix()]),
#'     `row_fields` and `col_fields` (data frames of metadata that belong to
#'     this matrix only, or `NULL`), `row_field_info`, `col_field_info` and
#'     `attributes`.}
#'   \item{`trees`}{A named list. Each tree is a list of
#'     `axis` (the name of the axis whose entries are the tips),
#'     `rooted`,
#'     `parent` (one node number per node: the entries of the axis come first,
#'     then the internal nodes, and the root last; `NA` for the root and for
#'     entries that are not in the tree),
#'     `length` (the branch above each node, or `NULL`),
#'     `label` and `support` (one value per internal node, or `NULL`) and
#'     `attributes`. [moxi_phylo()] converts it.}
#'   \item{`hierarchies`}{A named list. Each is a list of
#'     `axis`,
#'     `levels` (names of fields on that axis, broadest first),
#'     `confidence` (names of numeric fields with the confidence of each
#'     level, or `NA`) and `attributes`.}
#'   \item{`history`}{A data frame with one row per processing step, or
#'     `NULL`.}
#'   \item{`history_info`}{See *Fields*.}
#' }
#'
#' @section Names:
#' The names of axes, matrices, trees and hierarchies are one set: no two of them can be the same,
#' and the case of the letters A to Z does not tell two names apart. A matrix `proteins` can be over
#' an axis `proteins_cols`, but not over one that is called `Proteins`. No name but that of the first
#' axis can mean the samples, and none can be that of a matrix followed by `_attached_rows` or
#' `_attached_cols`, which stand for its `row_fields` and `col_fields` where each table needs a name.
#' The names of the fields of one axis differ in the same way, but a field can have the name of an
#' axis. The functions refuse other names, and [moxi_write()] refuses what was changed by hand.
#'
#' @section Fields:
#' A field is a column of a data frame. What a column cannot hold is in the
#' list next to the data frame (`field_info` and the like), under the name of
#' the field, as a list with either or both of
#' `attributes` (a named list, for example `list(unit = "years")`) and
#' `reason` (a factor with one element per row, that says why a value is
#' missing and is `NA` where one is present). Entries for columns that do not
#' exist are ignored.
#'
#' @section Attributes:
#' Attributes are named lists. A vector of length one is stored as a single
#' value, anything else as a sequence. Wrap a vector in [I()] to store a
#' sequence of length one. `data_owner`, `data_citation`, `file_author`,
#' `derived_from` and `computed_from` are always sequences, as the format requires.
#'
#' The format defines some keys and the type of each, for example `title`,
#' `description`, `data_license` and `identifier` for the file, or `unit` for
#' a field, which are one string each. A file in which one of them has another type
#' is invalid, so [moxi_write()] refuses to write it and [moxi_read()] to read it.
#' Any other key is your own, with a value of any type: `project`, or
#' `pH (water)`. A program that keeps something of its own in a file should put
#' its name before the key, as in `mieco:depth`, so that no other program takes
#' the same key.
#'
#' For `unit`, UCUM spelling (such as `mg/dL` or `ug/L`) is preferred, so that units
#' compare across files; moxi does not check it.
#'
#' @section History:
#' `history` has one row per processing step, oldest first. The format defines these
#' columns and the type of each. All are optional, and a file in which one of them has
#' another type is invalid. Other columns are your own, of any type.
#'
#' \describe{
#'   \item{`time`}{when the step ran, a `POSIXct`}
#'   \item{`tool`, `version`, `action`}{the software, its version, and what was done, as text}
#'   \item{`parameters`}{the settings, as text, preferably JSON}
#'   \item{`citations`}{what to cite for the step: a list with a character vector for each
#'     step, of DOIs or full references}
#'   \item{`inputs`}{the hashes of the files that the step read, a list like `citations`}
#'   \item{`environment`}{the platform and the versions of packages, as text, preferably JSON}
#'   \item{`duration`}{how long the step took, in seconds}
#' }
#'
#' @section Types:
#' \tabular{ll}{
#'   **moxi** \tab **R** \cr
#'   bool \tab logical \cr
#'   int8 to int64, uint8 to uint64 \tab integer, or double when a value does not fit \cr
#'   float32, float64 \tab double \cr
#'   string \tab character, marked as UTF-8 \cr
#'   enum \tab factor, or ordered factor; levels that are not used are kept \cr
#'   date \tab `Date` \cr
#'   datetime \tab `POSIXct` in UTC \cr
#'   ref (entry of an axis) \tab integer, counted from 1, with the name of the axis as the attribute `moxi_ref`; [moxi_ref()] makes one of identifiers, and [moxi_fields()] shows them \cr
#'   list \tab list of vectors; `NULL` for a missing list. There are no lists of lists
#' }
#'
#' `NA` is a missing value. `NaN` is a value of its own and stays `NaN`.
#'
#' Integers stay integers and doubles stay doubles. An integer vector is stored in
#' the narrowest integer type that holds it, and a double vector as float64, also
#' when all its values are whole numbers. The same holds for the cells of a
#' matrix: counts that are in a matrix of doubles are stored as float64, unless
#' the argument `type = "integer"` of [moxi_add_matrix()] says that they are
#' integers.
#'
#' Integers in a file that do not fit in an R integer, which holds values up to
#' 2^31 - 1, are read as doubles with the attribute `moxi_type = "integer"`, and
#' [moxi_write()] stores them as integers again. [moxi_type()] sets this
#' attribute. R drops it when a vector is subset.
#'
#' @section Threads and programs:
#' A file can be read while another program replaces it: [moxi_read()] gets the older
#' one or the new one, and never a part. Programs that write the same file take turns;
#' see the argument `lock` of [moxi_write()]. That includes the processes of the
#' parallel package.
#'
#' @section Limits:
#' - Integers of 2^53 and more are rounded to the nearest double, with a
#'   warning.
#' - `POSIXct` holds seconds as a double. The microseconds of the file are
#'   kept exactly for years from 1698 to 2242.
#' - The time zone of a `POSIXct` is not stored, only the moment. The format
#'   has the field attribute `tz` for it.
#'
#' @section Errors:
#' The condition of every error of this package has the class `"moxi_error"`, and
#' before that one of these, for use with [tryCatch()]:
#'
#' \tabular{ll}{
#'   `moxi_invalid` \tab the file breaks a rule of the format, or is damaged \cr
#'   `moxi_unsupported` \tab the file needs a newer version of the package \cr
#'   `moxi_limit` \tab something is too large, for the package or for R \cr
#'   `moxi_memory` \tab there is not enough memory \cr
#'   `moxi_io` \tab a file cannot be opened, read or written \cr
#'   `moxi_usage` \tab an argument is wrong, or an object cannot be stored
#' }
#'
#' Errors that R itself raises on the way, for example because it cannot
#' allocate a vector, have none of these classes.
#'
#' @useDynLib moxi, .registration = TRUE, .fixes = "C_"
#' @keywords internal
#' @aliases moxi-package moxi
"_PACKAGE"
