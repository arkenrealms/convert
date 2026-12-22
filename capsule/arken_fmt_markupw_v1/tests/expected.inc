// Reviewed output of every writer for Tour() and Literal() (markupw_tests.cpp --print).
const char* const expectedTour[8] = {
R"~~~~(Tour & more
===========

| Plain **bold**, *italic* and **both** with mid\ **wo**\ rd, a `site <https://example.org/a\_b?x=1&y=2>`__ and `mail <mailto:me@example.org>`__.
| Second line.

Lists
-----

- one

  1. one a
  2. one b

     - deep

- two

1. first
2. second

..

   Quoted one.

   Quoted *two*.

.. code-block:: python

   if a < b:
       print("*x*")

   end

.. list-table::
   :header-rows: 1

   * - Name
     - Value
   * - a\|b
     - **1**
   * -
     - | x
       | y

.. code-block::
   :class: code

     raw

     text

----

End.
)~~~~",
R"~~~~(= Tour & more

Plain *bold*, _italic_ and *_both_* with mid**wo**rd, a link:https://example.org/a&#95;b?x=1&y=2[site] and mailto:me@example.org[mail]. +
Second line.

== Lists

* one
.. one a
.. one b
*** deep
* two

//-

. first
. second

____
Quoted one.

Quoted _two_.
____

[source,python]
----
if a < b:
    print("*x*")

end
----

[%header,cols="2*"]
|===
|Name
|Value
|a&#124;b
|*1*
|
|x +
y
|===

----
  raw

  text
----

'''

End.
)~~~~",
R"~~~~(* Tour & more

Plain *bold*, /italic/ and */both/* with mid​*wo*​rd, a [[https://example.org/a_b?x=1&y=2][site]] and [[mailto:me@example.org][mail]].\\
Second line.

** Lists

- one
  1. one a
  2. one b
     - deep
- two


1. first
2. second

#+begin_quote
Quoted one.

Quoted /two/.
#+end_quote

#+begin_src python
if a < b:
    print("*x*")

end
#+end_src

| Name | Value |
|---+---|
| a\vert{}b | *1* |
| | x y |

#+begin_example -i
  raw

  text
#+end_example

-----

End.
)~~~~",
R"~~~~(= Tour & more =

Plain '''bold''', ''italic'' and '''''both''''' with mid'''wo'''rd, a [https://example.org/a_b?x=1&y=2 site] and [mailto:me@example.org mail].<br />Second line.

== Lists ==

* one
*# one a
*# one b
*#* deep
* two
# first
# second

<blockquote>
Quoted one.

Quoted ''two''.
</blockquote>

<syntaxhighlight lang="python">
if a < b:
    print("*x*")

end
</syntaxhighlight>

{| class="wikitable"
|-
! Name
! Value
|-
| a&#124;b
| '''1'''
|-
| 
| x<br />y
|}

<pre>
  raw

  text
</pre>

----

End.
)~~~~",
R"~~~~(h1. Tour & more

Plain *bold*, _italic_ and *_both_* with mid[*wo*]rd, a "site":https://example.org/a_b?x=1&y=2 and ["mail":mailto:me@example.org].
Second line.

h2. Lists

* one
## one a
## one b
*** deep
* two

# first
# second

bq. Quoted one.

bq. Quoted _two_.

bc(language-python).. if a < b:
    print("*x*")

end

p. <!-- -->

|_. Name |_. Value |
| a&#124;b | *1* |
| | x<br />y |

bc.. raw

  text

p. <!-- -->

<hr />

End.
)~~~~",
R"~~~~(====== Tour & more ======

Plain **bold**, //italic// and **//both//** with mid**wo**rd, a [[https://example.org/a_b?x=1&y=2|site]] and [[me@example.org|mail]].\\ Second line.

===== Lists =====

  * one
    - one a
    - one b
      * deep
  * two
  - first
  - second

> Quoted one.
> Quoted //two//.

<code python>
if a < b:
    print("*x*")

end
</code>

^ Name ^ Value ^
| a%%|%%b | **1** |
|  | x\\ y |

<code>
  raw

  text
</code>

----

End.
)~~~~",
R"~~~~(h1. Tour & more

Plain *bold*, _italic_ and *_both_* with mid{*}wo{*}rd, a [site|https://example.org/a_b?x=1&y=2] and [mail|mailto:me@example.org]. \\ Second line.

h2. Lists

* one
*# one a
*# one b
*#* deep
* two

# first
# second

{quote}
Quoted one.

Quoted _two_.
{quote}

{code:python}
if a < b:
    print("*x*")

end
{code}

|| Name || Value ||
| a&#124;b | *1* |
| | x \\ y |

{noformat}
  raw

  text
{noformat}

----

End.
)~~~~",
R"~~~~([h1]Tour & more[/h1]

Plain [b]bold[/b], [i]italic[/i] and [b][i]both[/i][/b] with mid[b]wo[/b]rd, a [url=https://example.org/a_b?x=1&y=2]site[/url] and [email=me@example.org]mail[/email].
Second line.

[h2]Lists[/h2]

[list]
[*]one
[list=1]
[*]one a
[*]one b
[list]
[*]deep
[/list]
[/list]
[*]two
[/list]
[list=1]
[*]first
[*]second
[/list]

[quote]
Quoted one.

Quoted [i]two[/i].
[/quote]

[code=python]
if a < b:
    print("*x*")

end
[/code]

[table]
[tr][th]Name[/th][th]Value[/th][/tr]
[tr][td]a|b[/td][td][b]1[/b][/td][/tr]
[tr][td][/td][td]x
y[/td][/tr]
[/table]

[code]
  raw

  text
[/code]

[hr]

End.
)~~~~",
};
const char* const expectedLiteral[8] = {
R"~~~~(\*b\* \_i\_ \`c\` \*\*x\*\* a_b [l](u) {m} <t> & &amp; http\://x.org me\@x.org

\1. one

\- dash

# hash

\= eq =

\| a \| b \|

\----

\> quote

h1. head

[b]no[/b] [[w]] {{t}} ''q'' //s// ~~d~~ %%n%% $x$ \\alpha C\:\\dir (c) -> ...
)~~~~",
R"~~~~(&#42;b&#42; &#95;i&#95; &#96;c&#96; &#42;&#42;x&#42;&#42; a_b &#91;l&#93;(u) &#123;m} &#60;t&#62; & &#38;amp; http&#58;//x.org me&#64;x.org

1&#46; one

&#45; dash

&#35; hash

&#61; eq =

&#124; a &#124; b &#124;

&#45;&#45;&#45;&#45;

&#62; quote

h1. head

&#91;b&#93;no&#91;/b&#93; &#91;&#91;w&#93;&#93; &#123;&#123;t}} ''q'' //s// &#126;&#126;d&#126;&#126; %%n%% $x$ &#92;alpha C&#58;&#92;dir (c) -&#62; .&#46;&#46;
)~~~~",
R"~~~~(#+OPTIONS: ^:{} -:nil

*​b* _​i_ `c` *​*​x** a_b [l](u) {m} <​t> & &amp; http​://x.org me@x.org

​1. one

​- dash

​# hash

= eq =

​| a | b |

​----

> quote

h1. head

[b]no[​/​b] [​[w]] {​{t}} ''q'' /​/​s// ~​~​d~~ %%n%% \dollar{}x$ \​alpha C​:\​dir (c) -> ...
)~~~~",
R"~~~~(&#42;b* _i_ `c` **x** a_b [l](u) {m} &lt;t&gt; & &amp;amp; http&#58;//x.org me@x.org

1. one

&#45; dash

&#35; hash

&#61; eq =

&#124; a | b |

&#45;---

&gt; quote

h1. head

[b]no&#91;/b] &#91;&#91;w&#93;&#93; &#123;&#123;t}&#125; &#39;&#39;q&#39;&#39; //s// ~&#126;d~&#126; %%n%% $x$ \alpha C&#58;\dir (c) -&gt; ...
)~~~~",
R"~~~~(&#42;b* &#95;i_ `c` &#42;&#42;x*&#42; a_b &#91;l](u) {m} &lt;t&gt; & &amp;amp; http&#58;//x.org me&#64;x.org

1. one

&#45; dash

&#35; hash

&#61; eq =

&#124; a | b |

&#45;&#45;&#45;&#45;

&gt; quote

&#104;1. head

&#91;b]no&#91;/b] &#91;&#91;w]] {{t}} ''q'' //s// &#126;&#126;d~&#126; &#37;&#37;n&#37;&#37; $x$ \alpha C&#58;\dir &#40;c) &#45;&gt; .&#46;&#46;
)~~~~",
R"~~~~(*b* _i_ `c` %%**%%x%%**%% a_b [l](u) {m} %%<%%t> & %%&%%amp; http%%://%%x.org me@x.org

1. one

- dash

# hash

= eq =

%%|%% a | b |

%%----%%

%%>%% quote

h1. head

[b]no[/b] %%[[%%w%%]]%% %%{{%%t%%}}%% %%''%%q%%''%% %%//%%s%%//%% %%~~%%d%%~~%% <nowiki>%%</nowiki>n<nowiki>%%</nowiki> $x$ \alpha C:\dir %%(%%c) %%->%% %%...%%
)~~~~",
R"~~~~(\*b* \_i_ `c` \*\*x*\* a_b \[l](u) \{m} <t> & &amp;amp; http&#58;//x.org me@x.org

1. one

\- dash

\# hash

= eq =

&#124; a | b |

\-\-\-\-

> quote

h1\. head

\[b]no\[/b] \[\[w]] \{\{t}} ''q'' //s// &#126;&#126;d~&#126; %%n%% $x$ &#92;alpha C&#58;&#92;dir (c) \-> ...
)~~~~",
R"~~~~(*b* _i_ `c` **x** a_b [​l](u) {m} <t> & &amp; http://x.org me@x.org

1. one

- dash

# hash

= eq =

| a | b |

----

> quote

h1. head

[​b]no[​/b] [[​w]] {{t}} ''q'' //s// ~~d~~ %%n%% $x$ \alpha C:\dir (c) -> ...
)~~~~",
};
