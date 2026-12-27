//! Where a check's time goes. With `RATTLE_TIMES` set, a line on stderr for each declaration that was checked: the
//! microseconds of elaboration and of the kernel, the steps of each, the module and the name. Without it, nothing is done.

use antt_elab::session::ModuleReport;

pub(super) fn say(modules: &[ModuleReport]) {
    if std::env::var_os("RATTLE_TIMES").is_none() {
        return;
    }
    for module in modules {
        for it in &module.decls {
            let (time, steps) = (&it.counters, &it.steps);
            eprintln!("TIME\t{}\t{}\t{}\t{}\t{}\t{}", time.elab_micros, time.kernel_micros, steps.elaboration, steps.kernel,
                      module.name, it.name);
        }
    }
}
