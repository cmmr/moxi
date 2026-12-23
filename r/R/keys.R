# The attribute keys that the format registers, by owner, with the type each
# must have (spec 15.1 to 15.5). "strings" is a sequence, the rest are scalars.
registered_keys <- list(
  file = c(
    title = "string", description = "string", comment = "string", data_owner = "strings", identifier = "string",
    data_license = "string", data_citation = "strings", file_written = "datetime", file_writer = "string",
    file_author = "strings", derived_from = "strings", default = "string"),
  axis = c(
    description = "string", feature_type = "string", seq_meth = "string", target_gene = "string",
    target_subfragment = "string", pcr_primers = "string", lib_layout = "string"),
  field = c(description = "string", unit = "string", ontology = "string", tz = "string"),
  matrix = c(
    description = "string", value_type = "string", unit = "string", transform = "string",
    normalization = "string", depth = "number", method = "string", run_date = "time",
    companion_of = "string", companion_role = "string"),
  tree = c(description = "string", method = "string", source = "string"),
  hierarchy = c(description = "string", source = "string", version = "string", classifier = "string"))

# The registered type of a key, or "" when it is not registered.
key_type <- function (owner_type, key) {
  type <- registered_keys[[owner_type]][key]
  if (is.na(type)) "" else type[[1L]]
}

# Checks one attribute and says whether it is stored as a scalar.
check_attribute <- function (owner_type, key, value, what) {
  if (is.null(value)) fail(what, ": the value is NULL; remove the attribute or use NA")
  type <- key_type(owner_type, key)
  sequence <- inherits(value, "AsIs")
  plain    <- !is.object(value) || identical(class(value), "AsIs")
  good <- switch(
    type,
    string   = is.character(value) && plain && length(value) == 1L && !sequence,
    strings  = is.character(value) && plain,
    number   = is.numeric(value) && plain && length(value) == 1L && !sequence,
    datetime = inherits(value, "POSIXct") && length(value) == 1L && !sequence,
    time     = inherits(value, c("Date", "POSIXct")) && length(value) == 1L && !sequence,
    TRUE)
  if (!good) {
    fail(what, ": the format wants ", switch(
      type, string = "one string", strings = "a character vector", number = "one number",
      datetime = "one POSIXct time", time = "one Date or POSIXct time"))
  }
  if (owner_type == "file" && key == "identifier" && identical(as.character(value), ""))
    fail(what, ": it must not be empty")
  if (owner_type == "file" && key == "derived_from" && !all(grepl("^[0-9a-f]{64}$", value)))
    fail(what, ": every element must be the sha256 of a moxi file")
  type != "strings" && length(value) == 1L && !sequence
}
