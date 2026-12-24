# How `moxi` reads trees from Newick text

`moxi create --tree` follows the rules on this page. They are not part of the
[file format](../../../spec/moxi-format.md), which says how a tree is stored and
not where it comes from. Other programs that read Newick are advised to follow
them too, so that the same text gives the same tree whichever program reads it.

A Newick string does not say whether its tree is rooted, and it has one slot
after each closing parenthesis that programs use for a name, for a support
value, or for both. Each rule can be overridden: `--rooted` and `--unrooted`,
`--underscores-as-blanks`, and `--node-labels name` or `support`.

## Rooting

- A `[&R]` or `[&U]` comment before the tree decides.
- Otherwise the tree is rooted when its outermost node has at most two
  children, and unrooted when it has three or more.

## Names of tips

Names of tips are identifiers of the axis and are matched byte for byte. An
underscore is not turned into a blank.

## The text after a closing parenthesis

- Text that is a number counts as a support value only when every such
  number in the tree is between 0 and 100. One number outside that range
  means the numbers are names, as in trees that name their nodes by integer
  identifiers, and all of them are stored as labels.
- `support:name` inside quotes, as in `'94.0:g__Azomonas'`, is split at the
  first colon when the part before it is a number between 0 and 100.
- Two numbers joined by a slash, as in `85.2/97`, are kept whole as the
  label, and the last number is the support value.
- Any other text is a label. A number inside quotes is a label, and does not
  count when deciding whether the numbers of a tree are support values.

## Support written elsewhere

Support written elsewhere is read too. When more than one of these gives a
value for the same branch, the first in this list is used, and text after
the closing parenthesis then stays a label:

1. the `support`, `bootstrap`, `posterior` and `prob` keys, in that order,
   of a `[&key=value]` comment;
2. the `B` tag of an NHX comment;
3. a number alone in a comment after the branch length, as in `:0.1[95]`;
4. the second field of `:length:bootstrap:probability`.

A support value belongs to the branch above its node, so one at the root, which
has no branch above it, is dropped. So are those of tips, for which the format
has no place.

Branch lengths and support values are stored as float64.

## Examples

| In the tree | Name | Support |
|---|---|---|
| `)95`, `)0.98` | | the number, when all such numbers in the tree are from 0 to 100 |
| `)57387` | `57387` | none, for this and all other numbers in the tree |
| `)Clade_A`, `)'95'` | the text | |
| `)'94.0:g__Azomonas'` (GTDB, Greengenes) | `g__Azomonas` | 94 |
| `)85.2/97` (IQ-TREE: SH-aLRT/UFBoot) | `85.2/97` | 97, the last number |
| `):0.1[95]` (RAxML) | | 95 |
| `)[&&NHX:B=95]` | | 95 |
| `)[&bootstrap=95]`, `posterior`, `prob`, `support` (BEAST, FigTree, MrBayes) | | 95 |
| `):0.1:95` (Rich Newick) | | 95 |
