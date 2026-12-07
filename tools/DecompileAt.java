// Ghidra headless post-script: decompiles the functions at given addresses,
// without analysing the whole program (use -noanalysis).
// Arguments: output file, then hex RVAs.
import ghidra.app.cmd.disassemble.DisassembleCommand;
import ghidra.app.cmd.function.CreateFunctionCmd;
import ghidra.app.decompiler.DecompInterface;
import ghidra.app.decompiler.DecompileResults;
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.listing.Function;
import java.io.PrintWriter;

public class DecompileAt extends GhidraScript {
    public void run() throws Exception {
        String[] args = getScriptArgs();
        for (int i = 1; i < args.length; i++) {
            Address at = currentProgram.getImageBase().add(Long.parseLong(args[i], 16));
            new DisassembleCommand(at, null, true).applyTo(currentProgram, monitor);
            new CreateFunctionCmd(at).applyTo(currentProgram, monitor);
        }
        DecompInterface decompiler = new DecompInterface();
        decompiler.openProgram(currentProgram);
        try (PrintWriter out = new PrintWriter(args[0], "UTF-8")) {
            for (int i = 1; i < args.length; i++) {
                Address at = currentProgram.getImageBase().add(Long.parseLong(args[i], 16));
                Function f = getFunctionAt(at);
                out.println("// rva " + args[i]);
                DecompileResults r = f == null ? null : decompiler.decompileFunction(f, 120, monitor);
                out.println(r != null && r.decompileCompleted()
                    ? r.getDecompiledFunction().getC() : "// failed");
            }
        }
        decompiler.dispose();
    }
}
