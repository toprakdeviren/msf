class C {
  var n = 0
  func a() -> () -> Int { { [self] in self.n } }
  func b() -> () -> Int { { [weak self] in self?.n ?? 0 } }
  func c() { let x = C(); _ = { [x] in x.n }; _ = { [weak x] in x?.n }; _ = { [y = x] in y.n } }
}
