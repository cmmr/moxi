# What the format wants the value of a key to be: "string", "strings" (a sequence),
# "number", "datetime" or "time" (a Date or a POSIXct); "" when it does not register
# the key for this kind of owner. For the columns of the history, it is what each step has.
key_type <- function (owner_type, key) .Call(C_moxi_r_key_type, owner_codes[[owner_type]], key)

# Checks a column of the history: one with a name that the format registers has the type that
# goes with it. `d` comes from describe().
check_history <- function (name, d, what) {
  type  <- key_type("history", name)
  v     <- if (type == "strings") d$child else d # NULL when it is not a list
  plain <- function (is) is(v$values) && v$logical == "none"
  good  <- switch(
    type,
    string   = , strings = plain(is.character),
    number   = plain(is.numeric),
    datetime = v$logical == "datetime",
    TRUE)
  if (!good || (type == "strings" && d$logical != "list")) {
    fail(what, ": the format wants ", switch(
      type, string = "a character vector", strings = "a list of character vectors", number = "numbers", datetime = "POSIXct times"))
  }
  if (name == "inputs" && !all(grepl("^[0-9a-f]{64}$", v$values)))
    fail(what, ": every element must be the sha256 of a file")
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
