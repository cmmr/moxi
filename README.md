# moxi

**Multi-Omics eXperiment Interchange** - a single-file binary format for
multi-omics datasets (amplicon and shotgun sequencing, protein expression,
metabolites, and similar), with a reference reader and writer in plain C.

> **Status: design draft.** Nothing here is final. There is no specification
> and no code yet. See [docs/design.md](docs/design.md) for the current
> proposal and its open questions.

## Why another format

Existing options (BIOM, phyloseq, rbiom, TreeSummarizedExperiment, h5ad) each
leave something out, and the binary ones need HDF5 to read. moxi aims for:

- **One file, many tables.** Any number of matrices over one shared set of
  samples, each with its own feature axis (ASVs, genes, proteins, metabolites).
- **Everything that belongs with the data.** Sample and feature metadata,
  trees, taxonomic and other hierarchies, missing values, and key-value
  annotations on the file, the axes, the fields and the matrices.
- **Typed, compact storage.** Integers and floats in the narrowest type that
  fits, sparse or dense chosen by the writer, strings, enums, and built-in
  compression.
- **No dependencies.** A small C99 library that can be copied into the `src/`
  directory of an R package, a Python extension, or anything else that can
  call C.

## Layout of this repository

| Path | Contents |
|---|---|
| `docs/design.md` | Draft design and open questions |

## License

MIT. See [LICENSE](LICENSE).
