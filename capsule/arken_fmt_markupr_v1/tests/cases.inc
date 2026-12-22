// syntax (rst, org, mediawiki, asciidoc, textile), name, source, model, counts.
// Regenerate with markupr_tests --print and review every line.
struct Case { int syntax; const char* name; const char* source; const char* model; const char* counts; };
const Case cases[] = {
    {0, "sections",
R"~~~~(=====
Title
=====

Part
----

Deep
~~~~

Next
----

日本
====

Text with a line
----

Sub
~~~
)~~~~",
R"~~~~(h1 Title
h2 Part
h3 Deep
h2 Next
h4 日本
h2 Text with a line
h3 Sub
)~~~~",
        ""},
    {0, "inline",
R"~~~~(An *emphasis*, **strong**, ``lit *x*``, \*not\*, a*b*c, 2 * 3 * 4, and
re\ **mid**\ word, `title`, :code:`x = 1`, :ref:`Text <target>`, :pep:`8`, "*quoted*" ("*") *\*star\**.

`Site <https://a.org/x>`_, again Site_, `two words`_, name_, anon__, `other anon`__ and missing_.
https://b.org/p(q). and <me@c.org>, |sub|, |logo|, |unknown|, a note [1]_ and `rel <docs/x.rst>`__, *open.

.. _two words: https://two.org/
.. _name: `two words`_
.. _multi: https://m.org/
   part
.. __: https://anon.org/1
__ https://anon.org/2
.. |sub| replace:: *replaced* text
.. |logo| image:: logo.png
   :alt: Logo
   :target: https://logo.org/
.. [1] The note.
)~~~~",
R"~~~~(p An {i}emphasis{}, {b}strong{}, lit *x*, *not*, a*b*c, 2 * 3 * 4, and re{b}mid{}word, title, x = 1, Text, PEP 8, "{i}quoted{}" ("*") {i}*star*{}.
p {<https://a.org/x>}Site{}, again {<https://a.org/x>}Site{}, {<https://two.org/>}two words{}, name, {<https://anon.org/1>}anon{}, {<https://anon.org/2>}other anon{} and missing. {<https://b.org/p(q)>}https://b.org/p(q){}. and <{<mailto:me@c.org>}me@c.org{}>, {i}replaced{} text, {<https://logo.org/>}Logo{}, |unknown|, a note [1] and {<docs/x.rst>}rel{}, *open.
p [1] The note.
)~~~~",
        "metadata_dropped=2 anchors_dropped=5 footnotes_kept=1 images_replaced=1 internal_links_flattened=4 inline_code_flattened=2 source_styles_dropped=3 unclosed_markup=1"},
    {0, "lists",
R"~~~~(* one
  continued

  second paragraph

  1. a
  2. b

     - deep
* two
- other

#. auto
#. auto

(a) letters
(b) more

A. Einstein was
not a list.

term
    Definition *one*.

    More.

-f FILE, --file=FILE  Read a file.
--long                Long.
)~~~~",
R"~~~~(ul0 one continued\nsecond paragraph
ol1 a
ol1 b
ul2 deep
ul0 two
ul0 other
ol0 auto
ol0 auto
ol0 letters
ol0 more
p A. Einstein was not a list.
p term
p Definition {i}one{}.
p More.
p -f FILE, --file=FILE\nRead a file.
p --long\nLong.
)~~~~",
        "fields_kept=2 definitions_flattened=1 item_paragraphs_joined=1"},
    {0, "literal",
R"~~~~(Paragraph::

    code  *raw*
      more

::

  alone

Quoted::

> a
> b

.. code-block:: python
   :linenos:

   def f():

       return 1

.. sourcecode:: c++

   x;

>>> 1 + 1
2

    A quote.

    -- Someone
)~~~~",
R"~~~~(p Paragraph:
code() code  *raw*\n  more
code() alone
p Quoted:
code() > a\n> b
code(python) def f():\n\n    return 1
code(c++) x;
code() >>> 1 + 1\n2
quote A quote.
quote -- Someone
)~~~~",
        "attributes_dropped=1"},
    {0, "tables",
R"~~~~(+------+-------+
| Name | Value |
+======+=======+
| a    | 1     |
| b    |       |
+------+---+---+
| wide | x | y |
+      +---+---+
|      | z     |
+------+-------+

=====  =====  ======
   Inputs     Output
------------  ------
  A      B    A or B
=====  =====  ======
False  False  *no*
True   False  Yes
       more   again
=====  =====  ======

.. list-table:: Caption
   :header-rows: 1

   * - H1
     - H2
   * - a
     - * x
       * y

.. csv-table::
   :header: "A", "B"

   "1, 2", "say ""hi"""
)~~~~",
R"~~~~(table
  | Name | Value |  |
  | a b | 1 |  |
  | wide | x | y |
  |  | z |  |
table
  | Inputs |  | Output |
  | A | B | A or B |
  | False | False | {i}no |
  | True | False more | Yes again |
p Caption
table
  | H1 | H2 |
  | a | - x\n- y |
table
  | A | B |
  | 1, 2 | say "hi" |
)~~~~",
        "attributes_dropped=1 captions_kept=1 cell_blocks_flattened=1 merged_cells_expanded=5"},
    {0, "directives",
R"~~~~(:Author: Me <me@a.org>
:Long: first
   second

.. note:: Careful
   here.

.. warning::

   - item

.. image:: pic.png
   :alt: A picture
   :target: https://a.org/

.. figure:: fig.png

   The caption.

.. toctree::
   :maxdepth: 2

   intro
   usage

.. a comment
   over lines

..

.. versionadded:: 2.0
   Works.

| line one
| line *two*

----------

End.
)~~~~",
R"~~~~(p :Author: Me <{<mailto:me@a.org>}me@a.org{}>
p :Long: first second
p {b}Note
p Careful here.
p {b}Warning
ul0 item
p {<https://a.org/>}A picture
p fig.png
p The caption.
code() .. toctree::\n   :maxdepth: 2\n\n   intro\n   usage
p {b}New in version 2.0
p Works.
p line one\nline {i}two
rule
p End.
)~~~~",
        "comments_dropped=2 literal_constructs=1 fields_kept=2 admonitions=3 images_replaced=2"},
    {1, "document",
R"~~~~(#+TITLE: The Title
#+AUTHOR: Me
#+TODO: WAIT | OVER
# a comment
Intro.
* TODO [#A] First *bold* :tag:other:
SCHEDULED: <2024-01-01 Mon>
:PROPERTIES:
:ID: x
:END:
Text over
two lines. \\
Break.
** WAIT Second
*** COMMENTED or not
******* Seven
-----
: fixed
:   width
[fn:1] A footnote.
)~~~~",
R"~~~~(h1 The Title
p Intro.
h1 First {b}bold
p Text over two lines.\nBreak.
h2 Second
h3 COMMENTED or not
h6 Seven
rule
code() fixed\n  width
p [fn:1] A footnote.
)~~~~",
        "comments_dropped=1 metadata_dropped=2 drawers_dropped=2 todo_keywords_dropped=2 tags_dropped=2 priorities_dropped=1 footnotes_kept=1 heading_levels_clamped=1"},
    {1, "inline",
R"~~~~(A *bold*, /italic/, */both/*, =code *x*=, ~verb~, +gone+, _under_, a*b*c, 2 * 3 * 4.
[[https://a.org][Text /x/]], [[https://b.org]], [[file:doc.org][Doc]], [[*Heading][See]], [[#id]], https://c.org/p. and
<https://d.org/>, \alpha{} \vert{} \to \unknown{}, <<target>>x, @@html:<b>@@, [fn:1], ​*x*​y, [[./img.png]], *open.
)~~~~",
R"~~~~(p A {b}bold{}, {i}italic{}, {bi}both{}, code *x*, verb, gone, under, a*b*c, 2 * 3 * 4. {<https://a.org>}Text {i<https://a.org>}x{}, {<https://b.org>}https://b.org{}, {<doc.org>}Doc{}, See, id, {<https://c.org/p>}https://c.org/p{}. and {<https://d.org/>}https://d.org/{}, α | → \unknown{}, x, , [fn:1], {b}x{}y, {<./img.png>}./img.png{}, *open.
)~~~~",
        "hidden_text_dropped=1 anchors_dropped=1 zero_width_spaces_dropped=2 images_replaced=1 internal_links_flattened=2 inline_code_flattened=2 source_styles_dropped=2 unclosed_markup=1"},
    {1, "lists",
R"~~~~(- one
  continued

  second paragraph
  1. a
  2) b
     + deep
- [X] done
- [ ] open
- term :: description

1. [@5] five
   #+BEGIN_SRC sh
   ls
   #+END_SRC
2. six


- new list
)~~~~",
R"~~~~(ul0 one continued\nsecond paragraph
ol1 a
ol1 b
ul2 deep
ul0 [X] done
ul0 [ ] open
ul0 term :: description
ol0 five
code(sh) ls
ol0 six
ul0 new list
)~~~~",
        "attributes_dropped=1 definitions_flattened=1 item_paragraphs_joined=1"},
    {1, "blocks",
R"~~~~(#+BEGIN_SRC emacs-lisp :results none
  (a)
    (b)
  ,* star
#+END_SRC
#+begin_example
  raw
#+end_example
#+BEGIN_QUOTE
Quoted /text/.

Second.
#+END_QUOTE
#+BEGIN_VERSE
one
 two
#+END_VERSE
#+BEGIN_COMMENT
hidden
#+END_COMMENT
#+BEGIN_CENTER
Centred.
#+END_CENTER
#+CAPTION: The table
#+ATTR_HTML: :x y
| Name | Value |
|------+-------|
| <l>  |       |
| a    | *1*   |
| b    |       |
#+TBLFM: $2=1
#+BEGIN_SRC never closed
)~~~~",
R"~~~~(code(emacs-lisp) (a)\n  (b)\n* star
code() raw
quote Quoted {i}text{}.
quote Second.
quote one\ntwo
p Centred.
p The table
table
  | Name | Value |
  | a | {b}1 |
  | b |  |
p #+BEGIN_SRC never closed
)~~~~",
        "comments_dropped=1 metadata_dropped=2 attributes_dropped=2 captions_kept=1 unclosed_markup=1"},
    {2, "document",
R"~~~~({{Infobox|a={{nested|{{{1|x}}}}}
|b=2}}
'''Topic''' is ''fine'' and '''''both''''' l'''avion''' d''''x'''. A<ref>note {{cite}}</ref> B<ref name="a" />.<!-- c -->
Same paragraph.

<!-- a whole line -->
== Head ''one'' ==
=== Sub ===
======= Seven =======
----
[[Page]], [[Page|text]], [[dog]]s, [[Help:Page (x)|]], [https://a.org A ''site''], [https://b.org], https://c.org/x. [[Category:Z]]
[[File:Pic.jpg|thumb|200px|The [[big]] picture|alt=x]]
&amp; &eacute; &#x41; &unknown; a<br>b <u>u</u> <code>c</code> <nowiki>''raw'' [[x]]</nowiki> <math>x^2</math> <foo> __NOTOC__
)~~~~",
R"~~~~(p {b}Topic{} is {i}fine{} and {bi}both{} l{b}avion{} d'{b}x{}. A B. Same paragraph.
h2 Head {i}one
h3 Sub
h6 = Seven =
rule
p Page, text, dogs, Page, {<https://a.org>}A {i<https://a.org>}site{}, {<https://b.org>}https://b.org{}, {<https://c.org/x>}https://c.org/x{}. The big picture & é A &unknown; a\nb u c ''raw'' [[x]] x^2 <foo>
)~~~~",
        "comments_dropped=2 metadata_dropped=2 templates_dropped=3 references_dropped=2 html_tags_dropped=2 literal_constructs=1 images_replaced=1 internal_links_flattened=5 inline_code_flattened=1"},
    {2, "lists",
R"~~~~(* one
* two
** nested
**# ordered
*: continued
# first
#* mixed
; term : definition
: indented
:: more
* last
 preformatted ''x''
  more

text
)~~~~",
R"~~~~(ul0 one
ul0 two
ul1 nested
ol2 ordered\ncontinued
ol0 first
ul1 mixed
p term
p definition
p indented
p more
ul0 last
code() preformatted x\n more
p text
)~~~~",
        "definitions_flattened=1 item_paragraphs_joined=1 indents_flattened=2"},
    {2, "blocks",
R"~~~~(<pre>
 raw ''x'' &lt;
</pre>
<syntaxhighlight lang="python" line>
def f(): pass
</syntaxhighlight>
<source lang=c>int x;</source>
<blockquote>
Quoted.

Twice.
</blockquote>
<gallery>
File:A.jpg|Caption
</gallery>
<pre>open
)~~~~",
R"~~~~(code()  raw ''x'' <
code(python) def f(): pass
code(c) int x;
quote Quoted.
quote Twice.
code() File:A.jpg|Caption
p open
)~~~~",
        "html_tags_dropped=1 literal_constructs=1"},
    {2, "tables",
R"~~~~({| class="wikitable" style="x"
|+ The caption
! Name !! style="a" | Value
|-
| a || '''1''' || [[x|y]]
|-
| rowspan="2" | tall
| colspan=2 | wide
|- style="b"
| c
| 
* item
* item
|-
| nested ||
{| class="inner"
| i1 || i2
|}
|}
After.
)~~~~",
R"~~~~(p The caption
table
  | Name | Value |
  | a | {b}1 | y |
  | tall | wide |  |
  |  | c | * item\n* item |
  | nested | i1 || i2 |
p After.
)~~~~",
        "captions_kept=1 internal_links_flattened=1 cell_blocks_flattened=2 merged_cells_expanded=2"},
    {3, "document",
R"~~~~(= Document Title
Author Name <a@b.org>
v1.0, 2024
:toc:
:url: https://a.org
:long: over \
  two lines
// comment

Preamble by {author} at {url}[Site], {long} and {unknown}.

== Section
=== Sub ===
Setext
~~~~~~

[NOTE]
====
Inside.
====

TIP: Short.

.Block title
****
Sidebar.
****

toc::[]

include::other.adoc[]

image::pic.png[A picture, 200]

ifdef::toc[]
Shown.
endif::[]
ifndef::toc[]
Hidden.
endif::[]
ifdef::nope[Hidden too.]

'''

////
hidden
////

End. +
Line.
)~~~~",
R"~~~~(h1 Document Title
p Preamble by Author Name at {<https://a.org>}Site{}, over two lines and {unknown}.
h2 Section
h3 Sub
h3 Setext
p {b}NOTE
p Inside.
p TIP: Short.
p Block title
p Sidebar.
p A picture
p Shown.
rule
p End.\nLine.
)~~~~",
        "comments_dropped=2 metadata_dropped=5 macros_dropped=7 conditional_lines_skipped=2 admonitions=1 captions_kept=1 images_replaced=1"},
    {3, "inline",
R"~~~~(*bold* _italic_ `mono` *_both_* a**b**c __d__e #mark# [.role]#text# H~2~O x^2^ "`curly`" it`'s \*no* a*b*c 2 * 3 * 4.
link:doc.html[Doc] https://a.org[Site^] https://b.org[] https://c.org/x. <https://d.org> me@e.org mailto:f@g.org[Mail] <<sec,See>> xref:x.adoc[X].
`+*lit*+` +pass _x_+ kbd:[Ctrl+C] image:i.png[Icon] icon:x[] footnote:[A note.] [[anchor]]after &copy; {plus} \{url} \https://z.org stem:[x^2] menu:File[Save] seelink:x.html[X] wordfootnote:[Y].
)~~~~",
R"~~~~(p {b}bold{} {i}italic{} mono {bi}both{} a{b}b{}c {i}d{}e mark text H2O x2 “curly” it’s *no* a*b*c 2 * 3 * 4. {<doc.html>}Doc{} {<https://a.org>}Site{} {<https://b.org>}https://b.org{} {<https://c.org/x>}https://c.org/x{}. {<https://d.org>}https://d.org{} {<mailto:me@e.org>}me@e.org{} {<mailto:f@g.org>}Mail{} See X. *lit* pass _x_ Ctrl+C Icon [A note.] after © + {url} https://z.org x^2 File > Save see{<x.html>}X{} word [Y].
)~~~~",
        "macros_dropped=1 attributes_dropped=1 anchors_dropped=1 literal_constructs=1 footnotes_kept=2 images_replaced=1 internal_links_flattened=2 inline_code_flattened=2 source_styles_dropped=7"},
    {3, "lists",
R"~~~~(* one
continued
** nested
*** deep
. ordered
.. inner
* two
+
Attached.
+
----
code
----
* [x] done

- dash

//-

. new list

term:: Definition.
other::
  Below.

 literal paragraph
   more
)~~~~",
R"~~~~(ul0 one continued
ul1 nested
ul2 deep
ol3 ordered
ol4 inner
ul0 two\nAttached.
code() code
ul0 [x] done
ul1 dash
ol0 new list
p term
p Definition.
p other
p Below.
code() literal paragraph\n  more
)~~~~",
        "comments_dropped=1 definitions_flattened=2 item_paragraphs_joined=1"},
    {3, "blocks",
R"~~~~([source,ruby]
----
puts 1 # <1>
----
<1> Callout

....
literal
....

[quote, Someone, Book]
____
Quoted.

Twice.
____

```js
x
```

[source,c]
int y;

[verse, Poet]
line one
line two

[,python]
----
z
----

--
Open block.
--

++++
<b>raw</b>
++++

----
unclosed
)~~~~",
R"~~~~(code(ruby) puts 1 # <1>
ol0 Callout
code() literal
quote Quoted.
quote Twice.
quote — Someone, Book
code(js) x
code(c) int y;
quote line one\nline two
quote — Poet
code(python) z
p Open block.
code() <b>raw</b>
code() unclosed
)~~~~",
        "literal_constructs=1 unclosed_markup=1"},
    {3, "tables",
R"~~~~(.Caption
[%header,cols="1,2a"]
|===
|Name |Value

|a
|* x
* y

2+|wide
.2+|tall |b
|c \| d
|===

[format=csv]
|===
1,"2,3"
|===

|===
|a |b
|c |d
|===
)~~~~",
R"~~~~(p Caption
table
  | Name | Value |
  | a | - x\n- y |
  | wide |  |
  | tall | b |
  |  | c | d |
table
  | 1 | 2,3 |
table
  | a | b |
  | c | d |
)~~~~",
        "captions_kept=1 cell_blocks_flattened=1 merged_cells_expanded=2"},
    {4, "document",
R"~~~~(h1. Title

h2(class). Second *bold*

A paragraph with
a line break.

p{color:red}. Styled.

bq. Quoted.

bq.. First.

Second.

p. After.

bc(ruby). x = 1

bc.. a

b

pre. raw *x*

notextile. <b>*x*</b>

###. hidden

fn1. The note.

---

<pre><code>
if a &lt; b
</code></pre>

<!-- comment -->
|a|b|
)~~~~",
R"~~~~(h1 Title
h2 Second {b}bold
p A paragraph with\na line break.
p Styled.
quote Quoted.
quote First.
quote Second.
p After.
code(ruby) x = 1
code() a\n\nb
code() raw *x*
p <b>*x*</b>
p [1] The note.
rule
code() if a < b
table
  | a | b |
)~~~~",
        "comments_dropped=2 literal_constructs=1 footnotes_kept=1"},
    {4, "inline",
R"~~~~(*strong* **b** _em_ __i__ *_both_* @code *x*@ -gone- +new+ ^up^ ~down~ %{color:red}span% ??cite?? a*b*c 2 * 3 * 4 in[*fix*]ed.
"Link":https://a.org/x. "(cls)Titled(tip)":/rel, "aliased":al ("in":https://b.org) ["br":https://c.org]s "$":https://d.org https://e.org/ "plain" text.
!pic.png(Alt)!:https://f.org !img/x.gif! wow! ==*raw*== <b>bold</b> <span>s</span> &amp; x[1]<br />next <foo>

[al]https://alias.org/
)~~~~",
R"~~~~(p {b}strong{} {b}b{} {i}em{} {i}i{} {bi}both{} code *x* gone new up down span cite a*b*c 2 * 3 * 4 in{b}fix{}ed.\n{<https://a.org/x>}Link{}. {</rel>}Titled{}, {<https://alias.org/>}aliased{} ({<https://b.org>}in{}) {<https://c.org>}br{}s {<https://d.org>}https://d.org{} {<https://e.org/>}https://e.org/{} "plain" text.\n{<https://f.org>}Alt{} img/x.gif wow! *raw* {b}bold{} s & x[1]\nnext <foo>
)~~~~",
        "metadata_dropped=1 html_tags_dropped=2 attributes_dropped=3 images_replaced=2 inline_code_flattened=1 source_styles_dropped=7"},
    {4, "lists and tables",
R"~~~~(* one
** nested
*# mixed
* two
more
# first
## inner

- term := definition

table(cls). Summary
|_. Name |_. Value |
| a |*1*|
|\2. wide |
|/2. tall | b |
| c |
(row). | d | @x y@ |
| two
lines | e |
)~~~~",
R"~~~~(ul0 one
ul1 nested
ol1 mixed
ul0 two\nmore
ol0 first
ol1 inner
p term
p definition
p Summary
table
  | Name | Value |
  | a | {b}1 |
  | wide |  |
  | tall | b |
  |  | c |
  | d | x y |
  | two\nlines | e |
)~~~~",
        "attributes_dropped=2 definitions_flattened=1 captions_kept=1 inline_code_flattened=1 merged_cells_expanded=2"},
};
