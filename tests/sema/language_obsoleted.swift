// Language availability of an SDK member (swift, obsoleted: 5.0, message:)
for c in "abc".characters { _ = c }
@available(swift, obsoleted: 4.0) func gone() {}
@available(swift, obsoleted: 5.0, message: "use y") func goneSaid() {}
gone()
goneSaid()
