// Lists every place where the C++ map code reads a style setting, found by Joern (https://github.com/joernio/joern, Apache-2.0).
//   READ  file line function reader how token path statement     token = the number, or the name of the constant holding it
//   SEEN  file line function token statement                     a number between 91 and 515 anywhere, for "stands in the code but is never read"
// Works on source text: the app itself is not compiled. Run by .github/workflows/trace-settings.yml.
import scala.util.Try
@main def exec(cpgFile: String, outFile: String) = {
  importCpg(cpgFile)
  val constant = "k[A-Z][A-Za-z0-9]*"
  def number(s: String): Option[Int] = Try(s.trim.replaceAll("(?i)[ul]+$", "").toInt).toOption
  def clean(s: String): String = s.replaceAll("\\s+", " ").take(260)
  def file(n: AstNode): String = Try(n.file.name.head).getOrElse("?").split('/').last
  def line(n: AstNode): Int = n.lineNumber.getOrElse(0)
  def function(n: CfgNode): String = Try(clean(n.method.name)).getOrElse("?")
  def statement(n: AstNode): String = {
    var at: AstNode = n
    var go = true
    while (go) Try(at.astParent).toOption match {
      case Some(up: Call) => at = up
      case _ => go = false
    }
    clean(at.code)
  }
  def tokens(n: AstNode): List[String] = n.ast.l.flatMap {
    case l: Literal => number(l.code).map(_.toString)
    case i: Identifier if i.name.matches(constant) => Some(i.name)
    case f: FieldIdentifier if f.canonicalName.matches(constant) => Some(f.canonicalName)
    case _ => None
  }.distinct
  val readers = cpg.call.name("has", "colour", "number", "integer").l.flatMap(c => c.argument.l.find(_.argumentIndex == 1).map(a => (c, c.name, a)))
  val compared = cpg.call.name("<operator>.equals", "<operator>.notEquals").l.flatMap { c =>
    val sides = c.argument.l
    if (sides.exists(_.code == "pid")) sides.find(_.code != "pid").map(a => (c, "bytes", a)) else None
  }
  val starts: List[CfgNode] = cpg.literal.l.filter(l => number(l.code).exists(v => v >= 91 && v <= 515)) ++ cpg.identifier.l.filter(_.name.matches(constant))
  val out = new java.io.PrintWriter(outFile)
  for ((call, reader, wanted) <- readers ++ compared) {
    val here = s"READ\t${file(call)}\t${line(call)}\t${function(call)}\t$reader"
    val direct = tokens(wanted)
    if (direct.nonEmpty) direct.foreach(t => out.println(s"$here\tdirect\t$t\t\t${statement(call)}"))
    else {
      val paths = Iterator.single(wanted: CfgNode).reachableByFlows(starts.iterator).l
      if (paths.isEmpty) out.println(s"$here\tunknown\t${clean(wanted.code)}\t\t${statement(call)}")
      paths.map { p =>
        val from = p.elements.head
        (tokens(from).headOption.getOrElse(clean(from.code)), p.elements.map(e => s"${file(e)}:${line(e)}").distinct.mkString(" > "))
      }.distinct.foreach { case (t, path) => out.println(s"$here\tpassed on\t$t\t$path\t${statement(call)}") }
    }
  }
  cpg.literal.l.filter(l => number(l.code).exists(v => v >= 91 && v <= 515)).foreach(l =>
    out.println(s"SEEN\t${file(l)}\t${line(l)}\t${function(l)}\t${number(l.code).get}\t${statement(l)}"))
  out.close()
  println(s"files ${cpg.file.size} functions ${cpg.method.size} readers ${readers.size} compared ${compared.size}")
}
