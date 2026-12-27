hello dot bf: an OpenDoctrines mod written in Brainfuck

Everything that is not one of the eight commands is a comment; so these
words avoid the full stop and the comma and the dash and the arrows and the
square brackets and the plus sign: each of them is a command
Lines that start with an at sign are directives for bfc and not code

Each run of text below was made with
  python3 bfc dot py   then   the text option   and the words to write
and every one starts with an open close pair around a minus sign
which empties the cell first because the tape is kept between hooks

@title Hello from Brainfuck

@load
Writes one line to the game log when the mod is enabled:
"Hello from Brainfuck!" and then a newline which ends the line

[-]>+++++++++[<++++++++>-]<.>+++++++[<++++>-]<+.+++++++..+++.>++++++++++
+++[<------>-]<-.>++++++++++[<+++++++>-]<.++++++++++++.---.--.>+++++++++
++[<------->-]<.>++++++++[<++++>-]<++.>++++++++[<++++++>-]<.>++++[<---->
-]<-.++++++++.+++++.--------.+++++++++++++++.>++++++[<--->-]<.++++++++.>
+++++++++[<-------->-]<--.>+++++++[<--->-]<--.

@post_turn
The input starts with the turn number and a newline; so after writing
"Brainfuck saw turn " the echo loop at the end copies the number across
and its newline finishes the log line

[-]>+++++++++++[<++++++>-]<.>++++++++[<++++++>-]<.>++++[<---->-]<-.+++++
+++.+++++.--------.+++++++++++++++.>++++++[<--->-]<.++++++++.>++++++++++
+++++[<----->-]<.>+++++++++[<+++++++++>-]<++.>++++++[<--->-]<.>+++++++[<
+++>-]<+.>++++++++++++[<------->-]<---.>++++++++++++[<+++++++>-]<.+.---.
----.>+++++++++++++[<------>-]<.
echo: ,[.,]

@draw
Runs every frame the panel is open; each finished line is one row

Row one: "Written in Brainfuck" and a full stop
[-]>++++++++++++[<+++++++>-]<+++.>+++++++++[<+++>-]<.---------.+++++++++
++..---------------.+++++++++.>+++++++++++++[<------>-]<.>+++++++++[<+++
+++++>-]<+.+++++.>+++++++++++++[<------>-]<.>++++++++[<++++>-]<++.>+++++
+++[<++++++>-]<.>++++[<---->-]<-.++++++++.+++++.--------.+++++++++++++++
.>++++++[<--->-]<.++++++++.>++++++++++[<------>-]<-.>++++++[<------>-]<.

Ask the game: "?turn" then a newline; the answer is queued as input
[-]>+++++++++[<+++++++>-]<.>+++++++++++++[<++++>-]<+.+.---.----.>+++++++
+++[<---------->-]<.
Row two: "Turn: " and then the echo loop copies the answer
[-]>++++++++++++[<+++++++>-]<.>++++++++[<++++>-]<+.---.----.>+++++++++++
++[<---->-]<.>+++++[<----->-]<-.
,[.,]

Ask again: "?countries"
[-]>+++++++++[<+++++++>-]<.>++++++[<++++++>-]<.++++++++++++.++++++.-----
--.++++++.--.---------.----.++++++++++++++.>+++++++++++++++[<------->-]<
.
Row three: "Countries: " and the echo
[-]>+++++++++++[<++++++>-]<+.>+++++++++++[<++++>-]<.++++++.-------.+++++
+.--.---------.----.++++++++++++++.>++++++++[<------->-]<-.>+++++[<-----
>-]<-.
,[.,]
