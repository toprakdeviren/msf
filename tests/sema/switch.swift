// Switch exhaustiveness: Bool, optional, tuple, enum payload, @unknown default (matching swiftc)
import Foundation
enum E { case a, b(Int), c(Bool, Int) }
func f(b: Bool, o: Int?, e: E, oe: E?, t: (Bool, Bool), d: ComparisonResult, s: FloatingPointSign) {
  switch b { case true: break }
  switch b { case true: break; case false: break }
  switch o { case .some(let x): _ = x }
  switch o { case let x?: _ = x; case nil: break }
  switch o { case .none: break; case .some: break }
  switch oe { case .a?: break; case .b?: break; case nil: break }
  switch oe { case .a?: break; case .b?: break; case .c?: break; case nil: break }
  switch t { case (true, _): break; case (false, true): break }
  switch t { case (true, _): break; case (false, _): break }
  switch t { case (_, true): break; case (true, false): break; case (false, false): break }
  switch e { case .a: break; case .b: break; case .c(true, _): break }
  switch e { case .a: break; case .b: break; case .c(true, _): break; case .c(false, _): break }
  switch d { case .orderedAscending: break; case .orderedSame: break; case .orderedDescending: break }
  switch d { case .orderedAscending: break; case .orderedSame: break }
  switch d { case .orderedAscending: break; case .orderedSame: break; @unknown default: break }
  switch e { case .a: break; @unknown default: break }
  switch e { case .a, .b, .c: break; @unknown default: break }
  switch s { case .plus: break; case .minus: break }
  switch (e, b) { case (.a, _): break; case (.b, true): break; case (_, false): break }
  switch (e, b) { case (.a, _), (.b, _), (.c, _): break }
}
