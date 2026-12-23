# Source BIOM files

Real microbiome tables (BIOM 2.1, HDF5) used as test input for moxi. Each
directory is one study; its files are different assays of that study. The
plain-text export of these files is in [`../source`](../source/README.md).

The files are unmodified copies from the `atima` repository
(`inst/projects/`), where they were built from the files the authors released.
The credits and licences below come from each file's own `comment` attribute
and from atima's `inst/projects/LICENSES.md`. The licence of `hmp50.biom` is
the one exception; see its section.

| File | Copied from (`atima/inst/projects/`) | Bytes | md5 | Samples | Features | Non-zeros | Licence |
|---|---|--:|---|--:|--:|--:|---|
| `glacier-forefield/glacier-forefield-16s.biom` | `Soil/` | 923586 | `b54bf0a5d8c34c3607a31824ac52e112` | 252 | 4697 | 210650 | CC BY 4.0 |
| `glacier-forefield/glacier-forefield-18s.biom` | `Soil/` | 338627 | `41b0ff6dd52b9f4432d843d7de44f461` | 243 | 1636 | 43174 | CC BY 4.0 |
| `panama-soil/panama-soil-16s.biom` | `Soil/` | 285275 | `b829f286b363ed6b2caa5d57693e6b6f` | 71 | 26266 | 59052 | CC BY 4.0 |
| `panama-soil/panama-soil-its.biom` | `Soil/` | 164884 | `484f393883af1c7de62209e0204cd201` | 69 | 10644 | 17284 | CC BY 4.0 |
| `panama-soil/panama-soil-amf.biom` | `Soil/` | 117402 | `aa17eb5c30791c35b24dd406ec086755` | 71 | 1488 | 4955 | CC BY 4.0 |
| `ibadan-homes/ibadan-homes-16s.biom` | `Engineered/Homes_Ibadan/` | 2055781 | `5edb98fcf857da7be525bda522d41ddf` | 197 | 16659 | 376387 | CC BY 4.0 |
| `ibadan-homes/ibadan-homes-its.biom` | `Engineered/Homes_Ibadan/` | 571593 | `9fd324deb3b89c5348d5997de21b7460` | 196 | 8565 | 40466 | CC BY 4.0 |
| `bean-rhizo/bean-rhizo-16s.biom` | `Plant/Common_bean/` | 2098508 | `c15fa9d92b9164187bd3e999a8063380` | 38 | 16656 | 222575 | MIT (ShadeLab) |
| `bean-rhizo/bean-rhizo-its.biom` | `Plant/Common_bean/` | 194979 | `bf3da8a810503dc0406953969354526e` | 39 | 1712 | 9639 | MIT (ShadeLab) |
| `hmp50/hmp50.biom` | (top level) | 183561 | `99ad8516b83fc94daaf61660dca82bbc` | 50 | 490 | 2487 | MIT (rbiom) |

## Attribution

### glacier-forefield

Bacterial 16S rRNA gene (V4-V5) and eukaryotic 18S rRNA gene (V4) OTUs of
soils along five glacier forefields in the Arctic and Antarctica.

- Publication: Sugden S, Kallenbach CM, Whyte LG (2026). Shared trajectories in
  soil microbial succession across five glacier forefields in the Arctic and
  Antarctica. *Global Change Biology* 32(11), e71217.
  [doi:10.1111/gcb.71217](https://doi.org/10.1111/gcb.71217)
- Data: the authors' rarefied phyloseq object and soil data, Zenodo
  [doi:10.5281/zenodo.20160005](https://doi.org/10.5281/zenodo.20160005)
- Licence: [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/)
- Changes: converted to BIOM by atima.

### panama-soil

Bacterial 16S, fungal ITS1 and arbuscular mycorrhizal fungal (AMF) 18S rRNA
gene ASVs of soils across tropical forest succession in Panama.

- Publication: Saltonstall K, van Breugel M, Navia W, Castillo H, Hall JS
  (2025). Soil microbial communities in dry and moist tropical forests exhibit
  distinct shifts in community composition but not diversity with succession.
  *Microbiology Spectrum* 13(3), e01931-24.
  [doi:10.1128/spectrum.01931-24](https://doi.org/10.1128/spectrum.01931-24)
- Data: the authors' ASV tables and metadata, Smithsonian figshare
  [doi:10.25573/data.27934533.v1](https://doi.org/10.25573/data.27934533.v1)
- Licence: [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/)
- Changes: converted to BIOM by atima.

### ibadan-homes

Bacterial 16S rRNA gene (V5-V6) and fungal ITS1 ASVs of settled airborne dust
in homes of children under five in Ibadan, Nigeria.

- Publication: Fakunle AG, Jafta N, Bossers A, Wouters IM, van Kersen W, Naidoo
  RN, Smit LAM (2023). Childhood lower respiratory tract infections linked to
  residential airborne bacterial and fungal microbiota. *Environmental
  Research* 231, 116063.
  [doi:10.1016/j.envres.2023.116063](https://doi.org/10.1016/j.envres.2023.116063)
- Data: the authors' phyloseq objects, Zenodo
  [doi:10.5281/zenodo.7599214](https://doi.org/10.5281/zenodo.7599214)
- Licence: [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/)
- Changes: converted to BIOM by atima. The bacterial table keeps only the ASVs
  found in five homes or more (16,659 of 107,487).

### bean-rhizo

Bacterial and archaeal 16S rRNA gene (V4) and fungal ITS OTUs of the common
bean rhizosphere across four US growing regions.

- Publication: Stopnisek N, Shade A (2021). Persistent microbiome members in the
  common bean rhizosphere: an integrated analysis of space, time, and plant
  genotype. *The ISME Journal* 15(9), 2708-2722.
  [doi:10.1038/s41396-021-00955-5](https://doi.org/10.1038/s41396-021-00955-5)
- Data: the authors' repository
  [ShadeLab/PAPER_Stopnisek_2019_BeanBiogeography](https://github.com/ShadeLab/PAPER_Stopnisek_2019_BeanBiogeography)
  at commit `0d22737`
- Licence: MIT, Copyright (c) 2019 ShadeLab (notice below)
- Changes: converted to BIOM by atima. The 16S table leaves out the OTUs with
  fewer than 10 reads in all (12,875 of 28,928).

### hmp50

16S rRNA gene amplicons of 50 samples from healthy volunteers of the Human
Microbiome Project.

- Publication: The Human Microbiome Project Consortium (2012). Structure,
  function and diversity of the healthy human microbiome. *Nature* 486, 207-214.
  [doi:10.1038/nature11234](https://doi.org/10.1038/nature11234)
- Data: the [Human Microbiome Project](https://hmpdacc.org), as the example
  dataset `hmp50` of the R package rbiom
- Licence: neither the file's `comment` nor atima's `LICENSES.md` names one for
  this file. It is listed here under the licence of rbiom, the package that
  distributes the dataset: MIT, Copyright (c) 2025 rbiom authors (notice below).
  The counts and sequences were checked to be identical to `rbiom::hmp50`.

## MIT licence

- `bean-rhizo/bean-rhizo-16s.biom`, `bean-rhizo/bean-rhizo-its.biom`:
  Copyright (c) 2019 ShadeLab
- `hmp50/hmp50.biom`: Copyright (c) 2025 rbiom authors

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.

The text dump in `../source` is derived from these files, so the same licences
and notices apply to it.
