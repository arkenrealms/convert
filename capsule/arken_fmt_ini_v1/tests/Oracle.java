import java.io.*;
import java.nio.charset.StandardCharsets;
import java.util.*;

/** java.util.Properties for oracle.py: one hexadecimal case per input line. */
public class Oracle {
    static byte[] bytes(String hex) { return HexFormat.of().parseHex(hex); }
    static String hex(String s) { return HexFormat.of().formatHex(s.getBytes(StandardCharsets.UTF_16BE)); }
    public static void main(String[] args) throws IOException {
        var in = new BufferedReader(new InputStreamReader(System.in, StandardCharsets.US_ASCII));
        var out = new PrintStream(new BufferedOutputStream(System.out), false, StandardCharsets.US_ASCII);
        for (String line; (line = in.readLine()) != null;) {
            if (args[0].equals("store")) { // key/value in UTF-8: the stored line without the date comment
                var part = line.split("/", -1);
                var p = new Properties();
                p.setProperty(new String(bytes(part[0]), StandardCharsets.UTF_8), new String(bytes(part[1]), StandardCharsets.UTF_8));
                var stored = new ByteArrayOutputStream();
                p.store(stored, null);
                var text = stored.toString(StandardCharsets.ISO_8859_1);
                out.println(HexFormat.of().formatHex(text.substring(text.indexOf('\n') + 1).getBytes(StandardCharsets.ISO_8859_1)));
                continue;
            }
            var p = new Properties();
            try { p.load(new StringReader(new String(bytes(line), StandardCharsets.UTF_8))); }
            catch (IllegalArgumentException e) { out.println("!"); continue; }
            var joined = new StringJoiner(" ");
            for (var e : p.entrySet()) joined.add(hex((String) e.getKey()) + "/" + hex((String) e.getValue()));
            out.println(joined);
        }
        out.flush();
    }
}
