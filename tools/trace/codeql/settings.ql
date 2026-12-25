/**
 * @name Where the map code reads each style setting
 * @description Every number from 91 to 515 that reaches the "which setting" argument of a style reader, also through constants, helper functions and lambdas.
 * @kind table
 * @id iosmaps/trace-settings
 */
import cpp
import semmle.code.cpp.dataflow.new.DataFlow

predicate reads(Expr wanted, string reader, Expr use) {
  exists(Call c |
    c.getTarget().getName() = ["has", "colour", "number", "integer"] and
    c.getTarget().getDeclaringType().getName() = "Values" and
    wanted = c.getArgument(0) and reader = c.getTarget().getName() and use = c
  )
  or
  exists(EqualityOperation e |
    e.getAnOperand().toString() = "pid" and wanted = e.getAnOperand() and wanted.toString() != "pid" and
    reader = "bytes" and use = e
  )
}

module SettingConfig implements DataFlow::ConfigSig {
  predicate isSource(DataFlow::Node n) { n.asExpr().getValue().toInt() in [91 .. 515] }
  predicate isSink(DataFlow::Node n) { reads(n.asExpr(), _, _) }
}

module Setting = DataFlow::Global<SettingConfig>;

from Expr wanted, string reader, Expr use, int setting, Expr start, string how
where
  reads(wanted, reader, use) and
  (
    // the number stands right there (also as the name of a constant, or one side of "a ? b : c")
    start = wanted.getAChild*() and setting = start.getValue().toInt() and setting in [91 .. 515] and how = "direct"
    or
    not exists(wanted.getValue()) and
    Setting::flow(DataFlow::exprNode(start), DataFlow::exprNode(wanted)) and
    setting = start.getValue().toInt() and how = "passed on"
  )
select setting, how, reader, use.getFile().getBaseName() as file, use.getLocation().getStartLine() as line,
  use.getEnclosingFunction().getName() as function, start.getFile().getBaseName() + ":" + start.getLocation().getStartLine() as from_,
  use.getEnclosingStmt().getLocation().getStartLine() as statement
