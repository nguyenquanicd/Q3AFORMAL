use q3aformal_model::parse_tir_model_for_replay;
use q3aformal_transition::{PdrInvariant, regenerate_product_pdr_obligations};
use std::collections::BTreeSet;
use std::{env, fs, path::Path};

fn read_invariant(path: &Path) -> Result<PdrInvariant, Box<dyn std::error::Error>> {
    let text = fs::read_to_string(path.join("invariant.txt"))?;
    let mut invariant = BTreeSet::new();
    for line in text.lines() {
        let Ok(mut clause) = line
            .split_whitespace()
            .map(str::parse::<i32>)
            .collect::<Result<Vec<_>, _>>()
        else {
            continue;
        };
        if clause.pop() != Some(0) {
            return Err("PDR invariant clause must end with zero".into());
        }
        invariant.insert(clause);
    }
    Ok(invariant)
}

fn main() -> Result<(), Box<dyn std::error::Error>> {
    let args: Vec<String> = env::args().collect();
    let model = parse_tir_model_for_replay(&fs::read_to_string(&args[1])?)?;
    let invariant = read_invariant(Path::new(&args[2]))?;
    let obligations = regenerate_product_pdr_obligations(&model, "p_safe", &invariant)?;
    for obligation in obligations {
        let generated = obligation.cnf.to_dimacs().into_bytes();
        let saved_path = Path::new(&args[2]).join(format!("{}.cnf", obligation.kind));
        let saved = fs::read(&saved_path)?;
        if generated == saved {
            println!("{}: EXACT MATCH", obligation.kind);
        } else {
            println!("{}: MISMATCH", obligation.kind);
            println!(
                "--- generated ---\n{}--- saved ---\n{}",
                String::from_utf8_lossy(&generated),
                String::from_utf8_lossy(&saved)
            );
        }
    }
    Ok(())
}
