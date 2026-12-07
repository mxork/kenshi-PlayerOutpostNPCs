import ghidra.app.script.GhidraScript;
import ghidra.app.decompiler.*;
import ghidra.program.model.address.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.symbol.*;
import ghidra.app.cmd.disassemble.DisassembleCommand;
import ghidra.app.cmd.function.CreateFunctionCmd;
import java.io.*;
import java.util.*;

public class DecompileLabelled extends GhidraScript {
    public void run() throws Exception {
        String[] a = getScriptArgs();
        String labels = a[0], targets = a[1], outPath = a[2];
        long base = currentProgram.getImageBase().getOffset();
        AddressSpace sp = currentProgram.getAddressFactory().getDefaultAddressSpace();
        SymbolTable st = currentProgram.getSymbolTable();
        BufferedReader br = new BufferedReader(new FileReader(labels));
        String line; int n = 0;
        while ((line = br.readLine()) != null) {
            int i = line.indexOf(' ');
            long rva = Long.parseLong(line.substring(0, i), 16);
            String nm = line.substring(i + 1);
            // shorten "public: float __cdecl AI::foo(args) __ptr64" -> "AI::foo"
            int p = nm.indexOf('(');
            String head = p > 0 ? nm.substring(0, p) : nm;
            String[] parts = head.trim().split(" ");
            String shortName = parts[parts.length - 1].replace("::", "__").replaceAll("[^A-Za-z0-9_~]", "_");
            try { st.createLabel(sp.getAddress(base + rva), shortName, SourceType.USER_DEFINED); n++; } catch (Exception e) {}
        }
        println("labels " + n);
        DecompInterface di = new DecompInterface();
        di.openProgram(currentProgram);
        PrintWriter out = new PrintWriter(new FileWriter(outPath));
        for (String t : targets.split(",")) {
            Address ad = sp.getAddress(base + Long.parseLong(t, 16));
            new DisassembleCommand(ad, null, true).applyTo(currentProgram, monitor);
            Function f = getFunctionAt(ad);
            if (f == null) { new CreateFunctionCmd(ad).applyTo(currentProgram, monitor); f = getFunctionAt(ad); }
            if (f == null) { out.println("// no function at " + t); continue; }
            // make callees functions too so calls get names
            for (Function c : f.getCalledFunctions(monitor)) {}
            DecompileResults r = di.decompileFunction(f, 120, monitor);
            out.println("// ===== " + t + " " + f.getName());
            out.println(r.getDecompiledFunction() == null ? "// failed: " + r.getErrorMessage() : r.getDecompiledFunction().getC());
        }
        out.close();
    }
}
