//! Compact incremental CNF construction for Rust-native RTL query encoders.

use crate::{Cnf, Literal};

#[derive(Clone, Debug, Eq, PartialEq)]
pub enum CnfBuildError {
    VariableLimit,
    InvalidLiteral(Literal),
    AllocationFailed(String),
}

impl std::fmt::Display for CnfBuildError {
    fn fmt(&self, formatter: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        match self {
            Self::VariableLimit => {
                formatter.write_str("CNF variable count exceeds the literal range")
            }
            Self::InvalidLiteral(literal) => {
                write!(formatter, "CNF clause has invalid literal {literal}")
            }
            Self::AllocationFailed(message) => formatter.write_str(message),
        }
    }
}

impl std::error::Error for CnfBuildError {}

/// Builds normalized clauses directly in the solver's flat CNF storage.
#[derive(Clone, Debug, Eq, PartialEq)]
pub struct CnfBuilder {
    cnf: Cnf,
}

impl Default for CnfBuilder {
    fn default() -> Self {
        Self {
            cnf: Cnf {
                variable_count: 0,
                clause_offsets: Vec::new(),
                literals: Vec::new(),
                contains_empty_clause: false,
            },
        }
    }
}

impl CnfBuilder {
    pub fn new() -> Self {
        Self::default()
    }

    /// Allocate a one-based DIMACS variable identifier.
    pub fn new_variable(&mut self) -> Result<Literal, CnfBuildError> {
        let next = self
            .cnf
            .variable_count
            .checked_add(1)
            .filter(|count| *count <= i32::MAX as u32)
            .ok_or(CnfBuildError::VariableLimit)?;
        self.cnf.variable_count = next;
        Ok(next as Literal)
    }

    /// Adds one clause, validating literals and normalizing duplicates and tautologies.
    pub fn add_clause(&mut self, clause: &[Literal]) -> Result<(), CnfBuildError> {
        for &literal in clause {
            let variable = literal.unsigned_abs();
            if literal == 0 || variable > self.cnf.variable_count {
                return Err(CnfBuildError::InvalidLiteral(literal));
            }
        }
        let mut owned = clause.to_vec();
        self.cnf
            .add_clause(&mut owned)
            .map_err(CnfBuildError::AllocationFailed)?;
        Ok(())
    }

    pub fn variable_count(&self) -> u32 {
        self.cnf.variable_count
    }

    pub fn clause_count(&self) -> usize {
        self.cnf.clause_count()
    }

    pub fn finish(self) -> Cnf {
        self.cnf
    }
}

#[cfg(test)]
mod tests {
    use super::{CnfBuildError, CnfBuilder};

    #[test]
    fn builder_allocates_variables_and_normalizes_clauses() {
        let mut builder = CnfBuilder::new();
        let a = builder.new_variable().unwrap();
        let b = builder.new_variable().unwrap();
        builder.add_clause(&[a, a, b]).unwrap();
        builder.add_clause(&[a, -a]).unwrap();
        assert_eq!(builder.variable_count(), 2);
        assert_eq!(builder.clause_count(), 1);
        assert_eq!(builder.finish().clause(0), Some(&[a, b][..]));
    }

    #[test]
    fn builder_rejects_zero_and_unallocated_literals() {
        let mut builder = CnfBuilder::new();
        assert_eq!(
            builder.add_clause(&[0]),
            Err(CnfBuildError::InvalidLiteral(0))
        );
        assert_eq!(
            builder.add_clause(&[1]),
            Err(CnfBuildError::InvalidLiteral(1))
        );
    }

    #[test]
    fn empty_clause_is_preserved_for_unsatisfiable_queries() {
        let mut builder = CnfBuilder::new();
        builder.add_clause(&[]).unwrap();
        let cnf = builder.finish();
        assert_eq!(cnf.clause_count(), 1);
        assert!(cnf.contains_empty_clause());
    }

    #[test]
    fn cnf_checks_complete_models_without_trusting_solver_status() {
        let mut builder = CnfBuilder::new();
        let a = builder.new_variable().unwrap();
        builder.add_clause(&[a]).unwrap();
        let cnf = builder.finish();
        assert!(cnf.satisfies_assignment(&[0, 1]));
        assert!(!cnf.satisfies_assignment(&[0, 0]));
        assert!(!cnf.satisfies_assignment(&[0, -1]));
        assert!(!cnf.satisfies_assignment(&[0]));
    }
}
