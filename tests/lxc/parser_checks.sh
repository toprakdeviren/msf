# Parser compiler validation checks.
cd "$TMP" || exit 1
cat > min.lx << 'EOF'
lines nl
pattern nl = U+000A
class letter = 'a'..'z'
token identifier
token punct
token newline
token eof
mode code
  letter+ -> emit identifier
  '(' | ')' | '[' | ']' | '+' | '*' | ',' -> emit punct
  ' '+ -> continue
  nl -> emit newline
  eof -> emit eof
EOF

try_p() {
    printf '%s\n' "$1" > p.syntax
    "$LXC" -p p.syntax min.lx t T "$TMP" > /dev/null 2> err; status=$?
    cat err; echo "exit $status"
}

# 1. Left recursion
try_p 'leaves identifier
start file
rule file -> node File = a* eof
rule a -> node A = b "," | identifier
rule b = a'

# 2. Rule shadowing lexer token kind
try_p 'leaves identifier
start file
rule file -> node File = identifier* eof
rule identifier -> node Word = "+"'

# 3. Multi-token spelling
try_p 'leaves identifier
start file
rule file -> node File = ("a b" | identifier)* eof'

# 4a. Duplicate start
try_p 'leaves identifier
start file
start file
rule file -> node File = identifier* eof'

# 4b. Two else groups
try_p 'leaves identifier punct
start file
rule file -> node File = e* eof
rule e -> fold Infix = identifier (punct identifier)*
precedence
  group A left "+" else
  group B left "*" else'

# 4c. Leading closed
try_p 'leaves identifier punct
start file
rule file -> node File = e* eof
rule e -> fold Infix = identifier (punct identifier)*
precedence
  group A left closed "+" else'

# 4d. Duplicate group name
try_p 'leaves identifier punct
start file
rule file -> node File = e* eof
rule e -> fold Infix = identifier (punct identifier)*
precedence
  group A left "+"
  group A left "*" else'

# 4e. Conflicting pairs
try_p 'leaves identifier punct
pairs "(" ")" "(" "]"
start file
rule file -> node File = identifier* eof'

# 7. Start rule without -> node
try_p 'leaves identifier
start file
rule file = identifier* eof'

# 11. ^split rejected
try_p 'leaves identifier punct
start file
rule file -> node File = ^split "+" eof'

# Two distinct pairs cannot share the same closer.
try_p 'pairs "(" ")" "[" ")"
start file
rule file -> node File = eof'

# Folding always needs a group for operators that the tables do not describe.
try_p 'leaves identifier
start file
rule file -> node File = expression eof
rule expression -> fold Infix = identifier'

# A hint evaluates its child at the same position.
try_p 'start file
rule file -> node File = hint loop | eof
rule loop = file'

# Finding a rule from a consuming branch cannot hide a leading cycle in another branch.
try_p 'start file
rule file -> node File = identifier loop | loop
rule loop = file'

# A successful SPLIT consumes bytes, so this recursive branch progresses.
try_p 'start file
rule file -> node File = split "+" file | eof'

# Postfix wrappers are a flat list in the meta-grammar and a nested tree after reading.
postfix=$(awk 'BEGIN { for (i = 0; i < 128; i++) printf "?" }')
try_p "start file
rule file -> node File = identifier${postfix} eof"

# A fold whose body only consumes discarded tokens cannot make an operand.
try_p 'start file
rule file -> node File = expression eof
rule expression -> fold Infix = identifier
precedence
  group Default left else'

# A definitely open final operator needs a right operand.
try_p 'leaves identifier
start file
rule file -> node File = expression eof
rule expression -> fold Infix = identifier ^"+"
precedence
  group Default left "+" else'
