precedencegroup Low { associativity: left
  lowerThan: AssignmentPrecedence }
infix operator |>: Low
func f() { x = a |> b }
