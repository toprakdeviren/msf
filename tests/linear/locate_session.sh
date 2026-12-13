# Latin-1 text (a lexer diagnostic on every accented letter) through a session, whose
# diagnostics (src/driver/diagnostics.c) once located each from byte 0
#. A unit is four lines.
awk -v n="$1" 'BEGIN {
  for (i = 0; i < n; i++) {
    printf "// caf\351 cr\350me br\373l\351e\n// r\351sum\351\n// na\357ve\n// \n"
  }
}'
