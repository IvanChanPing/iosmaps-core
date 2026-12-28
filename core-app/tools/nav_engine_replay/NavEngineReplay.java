package com.iosmaps.renderer.demo;
import java.io.*; import java.util.*;
/** Java side of the NavEngine parity replay (tools/nav_engine_replay/run.sh): reads <route> + <events>, prints one status
 * line per event in the same format as nav_engine_replay.cpp. Not shipped. */
public final class NavEngineReplay {
    static String fmt(double d) { return String.format(Locale.ROOT, "%.17g", d); }
    static String line(NavEngine.Status s) {
        return s.note + "|" + s.onRoute + "|" + s.offRoute + "|" + s.wantsReroute + "|" + s.arrived + "|" + s.projecting + "|" + s.goodMatch
            + "|" + s.step + "|" + s.misses + "|" + fmt(s.toManeuver) + "|" + fmt(s.remaining) + "|" + fmt(s.remainingSec) + "|" + fmt(s.along)
            + "|" + fmt(s.lat) + "|" + fmt(s.lng) + "|" + fmt(s.course) + "|" + fmt(s.distanceFromRoute) + "|" + fmt(s.speed);
    }
    public static void main(String[] a) throws Exception {
        Scanner r = new Scanner(new File(a[0])).useLocale(Locale.ROOT);
        int n = r.nextInt(); List<double[]> pl = new ArrayList<>();
        for (int i = 0; i < n; i++) pl.add(new double[]{r.nextDouble(), r.nextDouble()});
        int s = r.nextInt(); int[] end = new int[s]; double[] dist = new double[s]; int[] sec = new int[s];
        for (int i = 0; i < s; i++) { end[i] = r.nextInt(); dist[i] = r.nextDouble(); sec[i] = r.nextInt(); }
        r.next(); NavEngine.Arrival arr = null;
        if (r.hasNextDouble()) {
            arr = new NavEngine.Arrival(); arr.endOfRouteDistance = r.nextDouble(); arr.gateDistance = r.nextDouble();
            int np = r.nextInt(), nb = r.nextInt();
            for (int i = 0; i < np; i++) arr.points.add(new double[]{r.nextDouble(), r.nextDouble(), r.nextDouble()});
            for (int i = 0; i < nb; i++) arr.boxes.add(new double[]{r.nextDouble(), r.nextDouble(), r.nextDouble(), r.nextDouble(), r.nextDouble()});
        }
        NavEngine e = new NavEngine(pl, end, dist, sec, arr, 0);
        BufferedReader ev = new BufferedReader(new FileReader(a[1])); PrintWriter out = new PrintWriter(new BufferedWriter(new OutputStreamWriter(System.out)));
        out.println("total|" + fmt(e.totalMeters()) + "|" + e.stepCount());
        for (String l; (l = ev.readLine()) != null;) {
            String[] p = l.trim().split(" ");
            if (p[0].equals("T")) { NavEngine.Status st = e.onTick(Long.parseLong(p[1])); out.println(st == null ? "null" : line(st)); continue; }
            NavEngine.Fix f = new NavEngine.Fix(Double.parseDouble(p[1]), Double.parseDouble(p[2]), Double.parseDouble(p[3]), Double.parseDouble(p[4]),
                    Double.parseDouble(p[5]), Double.parseDouble(p[6]), Long.parseLong(p[7]));
            NavEngine.Status st = e.onFix(f); out.println(line(st));
            if (st.wantsReroute) { e.noteReroute(f); out.println("noted"); }
        }
        out.flush();
    }
}
