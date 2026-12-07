// Ghidra headless post-script: writes every function of the program as C.
// Argument: output file. See CLAUDE.md for the command line.
import ghidra.app.decompiler.DecompInterface;
import ghidra.app.decompiler.DecompileResults;
import ghidra.app.script.GhidraScript;
import ghidra.program.model.listing.Function;
import java.io.PrintWriter;

public class Decompile extends GhidraScript {
    public void run() throws Exception {
        DecompInterface decompiler = new DecompInterface();
        decompiler.openProgram(currentProgram);
        try (PrintWriter out = new PrintWriter(getScriptArgs()[0], "UTF-8")) {
            for (Function f : currentProgram.getFunctionManager().getFunctions(true)) {
                DecompileResults result = decompiler.decompileFunction(f, 60, monitor);
                out.println("// " + f.getName(true) + " @ " + f.getEntryPoint());
                out.println(result.decompileCompleted()
                    ? result.getDecompiledFunction().getC() : "// failed");
            }
        }
        decompiler.dispose();
    }
}
