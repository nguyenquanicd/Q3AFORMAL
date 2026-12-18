//! Experimental direct-property IC3/PDR search over the bounded packed T-IR
//! transition subset. Search results are candidates only; product proof
//! certification and counterexample replay are separate obligations.

use super::{
    BmcError, BoolValue, ProductConstantCache, SignalLayout, add_unit,
    direct_input_assumption_predicate, encode_expression, encode_product_expression, equate_vector,
    solve_query, validate_module, validate_property,
};
use q3aformal_model::TIRModule;
use q3aformal_sat::{Cnf, CnfBuilder, Literal, SatStatus, SolveLimits, solve_cnf};
use std::collections::{BTreeSet, HashMap};

const MAX_PDR_DEPTH: usize = 128;
const MAX_PDR_STATE_BITS: usize = 65_536;
const MAX_PDR_SIGNAL_BITS: usize = 65_536;
const MAX_PDR_CNF_VARIABLES: u32 = 250_000;
const MAX_PDR_CNF_CLAUSES: usize = 1_000_000;
const MAX_PDR_INVARIANT_LITERALS: usize = 1_000_000;

type Clause = Vec<Literal>;
pub type PdrInvariant = BTreeSet<Clause>;

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum PdrCertificationConclusion {
    CertifiedForTir,
    InvalidCandidate,
    InconsistentModel,
    Unknown,
    ResourceLimited,
}

#[derive(Clone, Debug, Eq, PartialEq)]
pub struct PdrCertificationResult {
    pub conclusion: PdrCertificationConclusion,
    pub checked_queries: usize,
    pub drat_checked_queries: usize,
    pub failed_obligation: Option<String>,
}

/// One independently checked UNSAT obligation from a PDR invariant
/// certificate. Query and proof bytes are handed to the caller one obligation
/// at a time so callers can persist them without retaining the whole
/// certificate in memory.
#[derive(Clone, Debug, Eq, PartialEq)]
pub struct PdrCertificateEvidence {
    pub query_kind: String,
    pub query_cnf: Vec<u8>,
    pub drat_proof: Vec<u8>,
    pub drat_records: u64,
}

/// A product-style aggregate PDR obligation regenerated from direct T-IR.
#[derive(Clone, Debug, Eq, PartialEq)]
pub struct ProductPdrObligationCnf {
    pub kind: String,
    pub cnf: Cnf,
}

type EvidenceSink<'a> = dyn FnMut(PdrCertificateEvidence) -> Result<(), String> + 'a;

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum PdrConclusion {
    InvariantCandidate,
    CounterexampleCandidate,
    InconsistentModel,
    Unknown,
    ResourceLimited,
}

#[derive(Clone, Debug, Eq, PartialEq)]
pub struct PdrSearchResult {
    pub conclusion: PdrConclusion,
    pub depth: usize,
    /// Candidate clauses are not a proof until the initiation, consecution,
    /// and safety obligations are separately checked.
    pub invariant_candidate: PdrInvariant,
    /// A counterexample candidate's relative depth, not a validated trace.
    pub counterexample_depth: Option<usize>,
    pub search_queries: usize,
    pub cnf_builds: usize,
}

#[derive(Clone, Debug)]
struct QueryBase {
    builder: CnfBuilder,
    current_state: Vec<Literal>,
    next_state: Vec<Literal>,
    property: BoolValue,
    frame_zero: Vec<BoolValue>,
    product_constants: ProductConstantCache,
}

impl QueryBase {
    fn constrain_input_assumptions(&mut self, module: &TIRModule) -> Result<(), BmcError> {
        let selected = self.property;
        for assumption in module
            .properties
            .iter()
            .filter(|item| item.kind == "assume")
        {
            direct_input_assumption_predicate(module, assumption)?;
            self.encode_product_property(module, &assumption.name)?;
            add_unit(&mut self.builder, self.property, true)?;
        }
        self.property = selected;
        Ok(())
    }

    fn new(
        module: &TIRModule,
        property_name: &str,
        transition: bool,
        initial: bool,
        product_parity: bool,
        encode_property: bool,
    ) -> Result<Self, BmcError> {
        let property = module
            .properties
            .iter()
            .find(|property| property.name == property_name)
            .ok_or_else(|| BmcError::new(format!("unknown property '{property_name}'")))?;
        let frame_count = if transition { 2 } else { 1 };
        let total_bits = module
            .signals
            .iter()
            .try_fold(0_usize, |bits, signal| {
                bits.checked_add(signal.width as usize)
            })
            .ok_or_else(|| BmcError::new("signal bit count exceeds platform limits"))?;
        let mut layouts = HashMap::with_capacity(module.signals.len());
        let mut offset = 0_usize;
        for signal in &module.signals {
            let width = usize::try_from(signal.width)
                .map_err(|_| BmcError::new("signal width exceeds platform limits"))?;
            layouts.insert(signal.name.as_str(), SignalLayout { offset, width });
            offset = offset
                .checked_add(width)
                .ok_or_else(|| BmcError::new("signal bit count exceeds platform limits"))?;
        }

        let mut builder = CnfBuilder::new();
        let mut frames = Vec::with_capacity(frame_count);
        for _ in 0..frame_count {
            let mut frame = Vec::with_capacity(total_bits);
            for _ in 0..total_bits {
                frame.push(BoolValue::Literal(builder.new_variable()?));
            }
            frames.push(frame);
        }
        let mut product_constants = (0..frame_count)
            .map(|_| ProductConstantCache::default())
            .collect::<Vec<_>>();

        if initial {
            for value in &module.initial_values {
                let layout = *layouts
                    .get(value.signal.as_str())
                    .ok_or_else(|| BmcError::new("initial value references an unknown signal"))?;
                let bits = value.value.to_uint64().map_err(|_| {
                    BmcError::new("initial value is outside the unsigned 64-bit PDR subset")
                })?;
                for bit in 0..layout.width {
                    add_unit(
                        &mut builder,
                        frames[0][layout.offset + bit],
                        ((bits >> bit) & 1) != 0,
                    )?;
                }
            }
        }

        // Product certificates preserve the reference's DIMACS clause order.
        // Encode both frames' combinational equations before the transition.
        let equation_groups = if product_parity {
            [(0, false), (1, false), (0, true)]
        } else {
            [(0, false), (0, true), (1, false)]
        };
        for (frame_index, next_state) in equation_groups {
            let equations = if next_state {
                if !transition {
                    continue;
                }
                &module.next_state_equations
            } else {
                if frame_index >= frame_count {
                    continue;
                }
                &module.combinational_equations
            };
            let target_frame = frame_index + usize::from(next_state);
            for equation in equations {
                let target = *layouts
                    .get(equation.target.as_str())
                    .ok_or_else(|| BmcError::new("PDR equation target is missing"))?;
                let value = if product_parity {
                    encode_product_expression(
                        &equation.expression,
                        &frames[frame_index],
                        &layouts,
                        &mut builder,
                        &mut product_constants[frame_index],
                    )?
                } else {
                    encode_expression(
                        &equation.expression,
                        &frames[frame_index],
                        &layouts,
                        &mut builder,
                    )?
                };
                equate_vector(
                    &mut builder,
                    &frames[target_frame][target.offset..target.offset + target.width],
                    &value,
                )?;
            }
        }

        let mut predicate = if !encode_property {
            vec![BoolValue::Constant(true)]
        } else if product_parity {
            encode_product_expression(
                &property.antecedent.terms[0].predicate,
                &frames[0],
                &layouts,
                &mut builder,
                &mut product_constants[0],
            )?
        } else {
            encode_expression(
                &property.antecedent.terms[0].predicate,
                &frames[0],
                &layouts,
                &mut builder,
            )?
        };
        // The reference product bit-blaster gives every derived constant a
        // shared SAT literal even when its input gates simplify (for example,
        // `q == q`). Materialize only at this product boundary so the query
        // retains the reference variable and unit-clause shape. Diagnostic
        // encodings keep their existing constant-folding behavior.
        if product_parity && encode_property {
            for value in &mut predicate {
                if let BoolValue::Constant(constant) = *value {
                    *value =
                        BoolValue::Literal(product_constants[0].literal(&mut builder, constant)?);
                }
            }
        }
        if predicate.len() != 1 {
            return Err(BmcError::new(
                "PDR property predicate did not lower to one bit",
            ));
        }

        let state_variables = |frame: usize| -> Result<Vec<Literal>, BmcError> {
            let mut variables = Vec::new();
            for equation in &module.next_state_equations {
                let target = *layouts
                    .get(equation.target.as_str())
                    .ok_or_else(|| BmcError::new("next-state target is missing"))?;
                if equation.target_width as usize != target.width {
                    return Err(BmcError::new("PDR state width does not match its signal"));
                }
                for value in &frames[frame][target.offset..target.offset + target.width] {
                    let BoolValue::Literal(literal) = value else {
                        return Err(BmcError::new(
                            "PDR state bit is not represented by a SAT variable",
                        ));
                    };
                    variables.push(*literal);
                }
            }
            Ok(variables)
        };

        let frame_zero = frames[0].clone();
        let product_constants_frame_zero = product_constants[0].clone();
        Ok(Self {
            builder,
            current_state: state_variables(0)?,
            next_state: if transition {
                state_variables(1)?
            } else {
                Vec::new()
            },
            property: predicate[0],
            frame_zero,
            product_constants: product_constants_frame_zero,
        })
    }

    fn encode_product_property(
        &mut self,
        module: &TIRModule,
        property_name: &str,
    ) -> Result<(), BmcError> {
        let property = module
            .properties
            .iter()
            .find(|property| property.name == property_name)
            .ok_or_else(|| BmcError::new(format!("unknown property '{property_name}'")))?;
        let mut layouts = HashMap::with_capacity(module.signals.len());
        let mut offset = 0_usize;
        for signal in &module.signals {
            let width = usize::try_from(signal.width)
                .map_err(|_| BmcError::new("signal width exceeds platform limits"))?;
            layouts.insert(signal.name.as_str(), SignalLayout { offset, width });
            offset = offset
                .checked_add(width)
                .ok_or_else(|| BmcError::new("signal bit count exceeds platform limits"))?;
        }
        let mut predicate = encode_product_expression(
            &property.antecedent.terms[0].predicate,
            &self.frame_zero,
            &layouts,
            &mut self.builder,
            &mut self.product_constants,
        )?;
        // The reference product bit-blaster materializes derived constants at
        // the property boundary, after the invariant has been added.
        for value in &mut predicate {
            if let BoolValue::Constant(constant) = *value {
                *value = BoolValue::Literal(
                    self.product_constants
                        .literal(&mut self.builder, constant)?,
                );
            }
        }
        if predicate.len() != 1 {
            return Err(BmcError::new(
                "PDR property predicate did not lower to one bit",
            ));
        }
        self.property = predicate[0];
        Ok(())
    }
}

enum Decision {
    Satisfiable(Vec<i8>),
    Unsatisfiable,
    Stopped,
}

struct PdrEngine {
    initial: QueryBase,
    unconstrained_initial: Option<QueryBase>,
    free_bad: QueryBase,
    transition_initial: QueryBase,
    transition_free: QueryBase,
    frames: Vec<PdrInvariant>,
    maximum_queries: usize,
    queries: usize,
    cnf_builds: usize,
    stored_literals: usize,
    depth: usize,
    candidate_depth: usize,
    stop: Option<PdrConclusion>,
    restart_search: bool,
    cover_goal: bool,
}

impl PdrEngine {
    fn new(
        module: &TIRModule,
        property_name: &str,
        maximum_depth: usize,
        maximum_queries: usize,
        cover_goal: bool,
    ) -> Result<Self, BmcError> {
        validate_module(module, 1)?;
        let property = module
            .properties
            .iter()
            .find(|property| property.name == property_name)
            .ok_or_else(|| BmcError::new(format!("unknown property '{property_name}'")))?;
        validate_property(module, property, cover_goal)?;
        if module.next_state_equations.is_empty() {
            return Err(BmcError::new("direct PDR requires at least one state bit"));
        }
        let state_bits = module
            .next_state_equations
            .iter()
            .try_fold(0_usize, |sum, equation| {
                sum.checked_add(equation.target_width as usize)
            })
            .ok_or_else(|| BmcError::new("PDR state-bit count exceeds platform limits"))?;
        if state_bits > MAX_PDR_STATE_BITS {
            return Err(BmcError::new("PDR state-bit limit reached"));
        }
        let signal_bits = module
            .signals
            .iter()
            .try_fold(0_usize, |sum, signal| {
                sum.checked_add(signal.width as usize)
            })
            .ok_or_else(|| BmcError::new("PDR signal-bit count exceeds platform limits"))?;
        if signal_bits > MAX_PDR_SIGNAL_BITS {
            return Err(BmcError::new("PDR total signal-bit limit reached"));
        }

        let mut initial = QueryBase::new(module, property_name, false, true, false, true)?;
        let mut free_bad = QueryBase::new(module, property_name, false, false, false, true)?;
        let mut transition_initial =
            QueryBase::new(module, property_name, true, true, false, true)?;
        let mut transition_free = QueryBase::new(module, property_name, true, false, false, true)?;
        let unconstrained_initial = module
            .properties
            .iter()
            .any(|item| item.kind == "assume")
            .then(|| initial.clone());
        for query in [
            &mut initial,
            &mut free_bad,
            &mut transition_initial,
            &mut transition_free,
        ] {
            query.constrain_input_assumptions(module)?;
        }

        Ok(Self {
            initial,
            unconstrained_initial,
            free_bad,
            transition_initial,
            transition_free,
            frames: vec![BTreeSet::new(); maximum_depth + 2],
            maximum_queries,
            queries: 0,
            cnf_builds: 0,
            stored_literals: 0,
            depth: 0,
            candidate_depth: 0,
            stop: None,
            cover_goal,
            restart_search: matches!(
                module.cnf_encoding.as_str(),
                "compact-v2" | "compact-v3" | "compact-v4" | "compact-v5" | "compact-v6"
            ),
        })
    }

    fn solve(&mut self, builder: CnfBuilder) -> Result<Decision, BmcError> {
        if self.stop.is_some() {
            return Ok(Decision::Stopped);
        }
        if self.queries >= self.maximum_queries {
            self.stop = Some(PdrConclusion::ResourceLimited);
            return Ok(Decision::Stopped);
        }
        if builder.variable_count() > MAX_PDR_CNF_VARIABLES
            || builder.clause_count() > MAX_PDR_CNF_CLAUSES
        {
            self.stop = Some(PdrConclusion::ResourceLimited);
            return Ok(Decision::Stopped);
        }
        self.queries += 1;
        self.cnf_builds += 1;
        let cnf = builder.finish();
        let mut solved = match solve_cnf(
            &cnf,
            SolveLimits {
                decisions: 100_000,
                propagations: 2_000_000,
                restart_search: self.restart_search,
            },
            &[],
        ) {
            Ok(solved) => solved,
            Err(error) => return Err(BmcError::new(error.to_string())),
        };
        match solved.status {
            SatStatus::Unsatisfiable => Ok(Decision::Unsatisfiable),
            SatStatus::Unknown => {
                self.stop = Some(PdrConclusion::Unknown);
                Ok(Decision::Stopped)
            }
            SatStatus::Satisfiable => {
                for value in solved.assignment.iter_mut().skip(1) {
                    if *value < 0 {
                        *value = 0;
                    }
                }
                if !cnf.satisfies_assignment(&solved.assignment) {
                    return Err(BmcError::new("PDR SAT assignment failed CNF validation"));
                }
                Ok(Decision::Satisfiable(solved.assignment))
            }
        }
    }

    fn add_invariant(
        builder: &mut CnfBuilder,
        invariant: &PdrInvariant,
        state: &[Literal],
    ) -> Result<(), BmcError> {
        for clause in invariant {
            Self::add_state_clause(builder, clause, state)?;
        }
        Ok(())
    }

    fn add_state_clause(
        builder: &mut CnfBuilder,
        clause: &[Literal],
        state: &[Literal],
    ) -> Result<(), BmcError> {
        let mut encoded = Vec::with_capacity(clause.len());
        for &literal in clause {
            let index = literal
                .unsigned_abs()
                .checked_sub(1)
                .ok_or_else(|| BmcError::new("PDR clause contains literal zero"))?
                as usize;
            let variable = *state
                .get(index)
                .ok_or_else(|| BmcError::new("PDR clause references an unknown state bit"))?;
            encoded.push(if literal < 0 { -variable } else { variable });
        }
        builder.add_clause(&encoded)?;
        Ok(())
    }

    fn add_cube(
        builder: &mut CnfBuilder,
        cube: &[Literal],
        state: &[Literal],
    ) -> Result<(), BmcError> {
        for &literal in cube {
            let index = literal
                .unsigned_abs()
                .checked_sub(1)
                .ok_or_else(|| BmcError::new("PDR cube contains literal zero"))?
                as usize;
            let variable = *state
                .get(index)
                .ok_or_else(|| BmcError::new("PDR cube references an unknown state bit"))?;
            builder.add_clause(&[if literal < 0 { -variable } else { variable }])?;
        }
        Ok(())
    }

    fn state_cube(assignment: &[i8], variables: &[Literal]) -> Result<Clause, BmcError> {
        let mut cube = Vec::with_capacity(variables.len());
        for (index, variable) in variables.iter().enumerate() {
            let value = *assignment
                .get(variable.unsigned_abs() as usize)
                .ok_or_else(|| BmcError::new("PDR SAT assignment omitted a state variable"))?;
            if value < 0 {
                return Err(BmcError::new(
                    "PDR SAT assignment contains an unassigned state bit",
                ));
            }
            let position = i32::try_from(index + 1)
                .map_err(|_| BmcError::new("PDR state position exceeds literal range"))?;
            cube.push(if value == 1 { position } else { -position });
        }
        Ok(cube)
    }

    fn bad_state(&mut self, level: usize) -> Result<Option<Clause>, BmcError> {
        let base = if level == 0 {
            self.initial.clone()
        } else {
            self.free_bad.clone()
        };
        let mut builder = base.builder;
        Self::add_invariant(&mut builder, &self.frames[level], &base.current_state)?;
        add_unit(&mut builder, base.property, self.cover_goal)?;
        match self.solve(builder)? {
            Decision::Satisfiable(assignment) => {
                Self::state_cube(&assignment, &base.current_state).map(Some)
            }
            Decision::Unsatisfiable | Decision::Stopped => Ok(None),
        }
    }

    fn intersects_initial(&mut self, cube: &[Literal]) -> Result<bool, BmcError> {
        let initial = self.unconstrained_initial.as_ref().unwrap_or(&self.initial);
        let mut builder = initial.builder.clone();
        Self::add_cube(&mut builder, cube, &initial.current_state)?;
        match self.solve(builder)? {
            Decision::Satisfiable(_) => Ok(true),
            Decision::Unsatisfiable | Decision::Stopped => Ok(false),
        }
    }

    fn predecessor(&mut self, cube: &[Literal], level: usize) -> Result<Option<Clause>, BmcError> {
        let base = if level == 0 {
            self.transition_initial.clone()
        } else {
            self.transition_free.clone()
        };
        let mut builder = base.builder;
        Self::add_invariant(&mut builder, &self.frames[level], &base.current_state)?;
        Self::add_cube(&mut builder, cube, &base.next_state)?;
        match self.solve(builder)? {
            Decision::Satisfiable(assignment) => {
                Self::state_cube(&assignment, &base.current_state).map(Some)
            }
            Decision::Unsatisfiable | Decision::Stopped => Ok(None),
        }
    }

    fn block(
        &mut self,
        mut cube: Clause,
        level: usize,
        search_depth: usize,
    ) -> Result<bool, BmcError> {
        if self.intersects_initial(&cube)? {
            self.candidate_depth = search_depth.saturating_sub(level);
            return Ok(false);
        }
        if self.stop.is_some() {
            return Ok(false);
        }
        if level == 0 {
            return Err(BmcError::new(
                "PDR predecessor missed the initial-state restriction",
            ));
        }
        while let Some(prior) = self.predecessor(&cube, level - 1)? {
            if self.stop.is_some() || !self.block(prior, level - 1, search_depth)? {
                return Ok(false);
            }
        }
        if self.stop.is_some() {
            return Ok(false);
        }

        let group_size = if cube.len() < 8 { 1 } else { cube.len() / 2 };
        let mut first = 0;
        while first < cube.len() {
            let count = group_size.min(cube.len() - first);
            first += self.retain_required_literals(&mut cube, first, count, level - 1)?;
            if self.stop.is_some() {
                return Ok(false);
            }
        }
        for literal in &mut cube {
            *literal = -*literal;
        }
        for index in 1..=level {
            self.add(index, cube.clone())?;
        }
        Ok(true)
    }

    fn retain_required_literals(
        &mut self,
        cube: &mut Clause,
        first: usize,
        count: usize,
        predecessor_level: usize,
    ) -> Result<usize, BmcError> {
        let mut reduced = cube.clone();
        reduced.drain(first..first + count);
        if !self.intersects_initial(&reduced)?
            && self.predecessor(&reduced, predecessor_level)?.is_none()
        {
            if self.stop.is_some() {
                return Ok(count);
            }
            *cube = reduced;
            return Ok(0);
        }
        if self.stop.is_some() || count == 1 {
            return Ok(count);
        }
        let half = count / 2;
        let retained = self.retain_required_literals(cube, first, half, predecessor_level)?;
        if self.stop.is_some() {
            return Ok(retained + count - half);
        }
        Ok(retained
            + self.retain_required_literals(
                cube,
                first + retained,
                count - half,
                predecessor_level,
            )?)
    }

    fn add(&mut self, level: usize, clause: Clause) -> Result<(), BmcError> {
        if clause.len() > MAX_PDR_INVARIANT_LITERALS.saturating_sub(self.stored_literals) {
            self.stop = Some(PdrConclusion::ResourceLimited);
            return Ok(());
        }
        if self.frames[level].insert(clause.clone()) {
            self.stored_literals += clause.len();
        }
        Ok(())
    }

    fn push(&mut self, level: usize, clause: &[Literal]) -> Result<bool, BmcError> {
        let base = self.transition_free.clone();
        let mut builder = base.builder;
        Self::add_invariant(&mut builder, &self.frames[level], &base.current_state)?;
        let violation: Clause = clause.iter().map(|literal| -*literal).collect();
        Self::add_cube(&mut builder, &violation, &base.next_state)?;
        match self.solve(builder)? {
            Decision::Unsatisfiable => Ok(true),
            Decision::Satisfiable(_) | Decision::Stopped => Ok(false),
        }
    }

    fn run(&mut self, maximum_depth: usize) -> Result<PdrSearchResult, BmcError> {
        match self.solve(self.initial.builder.clone())? {
            Decision::Unsatisfiable => {
                return Ok(self.result(PdrConclusion::InconsistentModel, 0, BTreeSet::new(), None));
            }
            Decision::Stopped => {
                return Ok(self.result(
                    self.stop.unwrap_or(PdrConclusion::Unknown),
                    0,
                    BTreeSet::new(),
                    None,
                ));
            }
            Decision::Satisfiable(_) => {}
        }
        if self.bad_state(0)?.is_some() {
            return Ok(self.result(
                PdrConclusion::CounterexampleCandidate,
                0,
                BTreeSet::new(),
                Some(0),
            ));
        }
        if let Some(stop) = self.stop {
            return Ok(self.result(stop, 0, BTreeSet::new(), None));
        }

        for depth in 1..=maximum_depth {
            self.depth = depth;
            while let Some(bad) = self.bad_state(depth)? {
                if !self.block(bad, depth, depth)? {
                    if let Some(stop) = self.stop {
                        return Ok(self.result(stop, depth, BTreeSet::new(), None));
                    }
                    return Ok(self.result(
                        PdrConclusion::CounterexampleCandidate,
                        depth,
                        BTreeSet::new(),
                        Some(self.candidate_depth),
                    ));
                }
            }
            if let Some(stop) = self.stop {
                return Ok(self.result(stop, depth, BTreeSet::new(), None));
            }

            for level in 1..=depth {
                let clauses: Vec<_> = self.frames[level].iter().cloned().collect();
                for clause in clauses {
                    if self.frames[level + 1].contains(&clause) {
                        continue;
                    }
                    if self.push(level, &clause)? {
                        self.add(level + 1, clause)?;
                    }
                    if let Some(stop) = self.stop {
                        return Ok(self.result(stop, depth, BTreeSet::new(), None));
                    }
                }
                if self.frames[level] == self.frames[level + 1] {
                    return Ok(self.result(
                        PdrConclusion::InvariantCandidate,
                        depth,
                        self.frames[level].clone(),
                        None,
                    ));
                }
            }
        }
        Ok(self.result(PdrConclusion::Unknown, maximum_depth, BTreeSet::new(), None))
    }

    fn result(
        &self,
        conclusion: PdrConclusion,
        depth: usize,
        invariant_candidate: PdrInvariant,
        counterexample_depth: Option<usize>,
    ) -> PdrSearchResult {
        PdrSearchResult {
            conclusion,
            depth,
            invariant_candidate,
            counterexample_depth,
            search_queries: self.queries,
            cnf_builds: self.cnf_builds,
        }
    }
}

/// Search for an inductive invariant for a direct one-term assertion.
///
/// This implementation intentionally reports only candidates. It does not
/// replay a counterexample or generate/check the three PDR certificates, so a
/// candidate must not be presented as a product-level `PROVEN` result.
pub fn search_direct_pdr_candidate(
    module: &TIRModule,
    property_name: &str,
    maximum_depth: usize,
    maximum_search_queries: usize,
) -> Result<PdrSearchResult, BmcError> {
    search_direct_pdr_goal(
        module,
        property_name,
        maximum_depth,
        maximum_search_queries,
        false,
    )
}

/// Search for a reachable sample satisfying a direct cover property.
pub fn search_direct_pdr_cover_candidate(
    module: &TIRModule,
    property_name: &str,
    maximum_depth: usize,
    maximum_search_queries: usize,
) -> Result<PdrSearchResult, BmcError> {
    search_direct_pdr_goal(
        module,
        property_name,
        maximum_depth,
        maximum_search_queries,
        true,
    )
}

fn search_direct_pdr_goal(
    module: &TIRModule,
    property_name: &str,
    maximum_depth: usize,
    maximum_search_queries: usize,
    cover_goal: bool,
) -> Result<PdrSearchResult, BmcError> {
    if maximum_depth == 0 || maximum_depth > MAX_PDR_DEPTH {
        return Err(BmcError::new("PDR depth must be in 1..128"));
    }
    if maximum_search_queries == 0 {
        return Err(BmcError::new("PDR search query limit must be positive"));
    }
    let mut engine = PdrEngine::new(
        module,
        property_name,
        maximum_depth,
        maximum_search_queries,
        cover_goal,
    )?;
    engine.run(maximum_depth)
}

/// Build the product-parity CNF for feasibility of the initial sample.
///
/// This query is used by a product PDR route to avoid returning a vacuous
/// `PROVEN` result when the elaborated transition system has no feasible
/// initial sample. The property itself is intentionally not constrained.
pub fn product_initial_feasibility_cnf(
    module: &TIRModule,
    property_name: &str,
) -> Result<Cnf, BmcError> {
    validate_module(module, 1)?;
    let property = module
        .properties
        .iter()
        .find(|property| property.name == property_name)
        .ok_or_else(|| BmcError::new(format!("unknown property '{property_name}'")))?;
    validate_property(module, property, property.kind == "cover")?;
    let mut query = QueryBase::new(module, property_name, false, true, true, false)?;
    query.constrain_input_assumptions(module)?;
    Ok(query.builder.finish())
}

enum ObligationStatus {
    Unsatisfiable,
    Satisfiable,
    Unknown,
    ResourceLimited,
}

fn check_certificate_query(
    builder: CnfBuilder,
    result: &mut PdrCertificationResult,
    maximum_queries: usize,
    limits: SolveLimits,
    evidence_kind: &str,
    evidence_sink: Option<&mut EvidenceSink<'_>>,
) -> Result<ObligationStatus, BmcError> {
    if result.checked_queries >= maximum_queries {
        return Ok(ObligationStatus::ResourceLimited);
    }
    if builder.variable_count() > MAX_PDR_CNF_VARIABLES
        || builder.clause_count() > MAX_PDR_CNF_CLAUSES
    {
        return Ok(ObligationStatus::ResourceLimited);
    }
    let cnf = builder.finish();
    let query_cnf = evidence_sink.as_ref().map(|_| cnf.to_dimacs().into_bytes());
    let checked = solve_query(cnf, 0, limits, evidence_sink.is_some())?;
    result.checked_queries += 1;
    match checked.status {
        SatStatus::Satisfiable => Ok(ObligationStatus::Satisfiable),
        SatStatus::Unknown => Ok(ObligationStatus::Unknown),
        SatStatus::Unsatisfiable if checked.drat_checked => {
            result.drat_checked_queries += 1;
            if let Some(sink) = evidence_sink {
                let proof = checked.drat_proof.ok_or_else(|| {
                    BmcError::new("checked PDR proof body was not retained for evidence")
                })?;
                sink(PdrCertificateEvidence {
                    query_kind: evidence_kind.to_owned(),
                    query_cnf: query_cnf
                        .ok_or_else(|| BmcError::new("PDR evidence query was not captured"))?,
                    drat_records: checked.drat_records,
                    drat_proof: proof,
                })
                .map_err(BmcError::new)?;
            }
            Ok(ObligationStatus::Unsatisfiable)
        }
        SatStatus::Unsatisfiable => Err(BmcError::new(
            "PDR certification query was UNSAT without an independently checked DRAT proof",
        )),
    }
}

fn certification_stop(
    result: &PdrCertificationResult,
    status: ObligationStatus,
) -> Option<PdrCertificationResult> {
    let conclusion = match status {
        ObligationStatus::Unknown => PdrCertificationConclusion::Unknown,
        ObligationStatus::ResourceLimited => PdrCertificationConclusion::ResourceLimited,
        ObligationStatus::Unsatisfiable | ObligationStatus::Satisfiable => return None,
    };
    Some(PdrCertificationResult {
        conclusion,
        checked_queries: result.checked_queries,
        drat_checked_queries: result.drat_checked_queries,
        failed_obligation: result.failed_obligation.clone(),
    })
}

/// Independently checks a candidate invariant against the bounded T-IR model.
/// Every required UNSAT obligation is accepted only after DRAT validation.
/// `CertifiedForTir` does not certify that the RTL frontend produced the model.
pub fn certify_direct_pdr_invariant(
    module: &TIRModule,
    property_name: &str,
    invariant: &PdrInvariant,
    maximum_queries: usize,
    limits: SolveLimits,
) -> Result<PdrCertificationResult, BmcError> {
    certify_direct_pdr_invariant_impl(
        module,
        property_name,
        invariant,
        maximum_queries,
        limits,
        None,
    )
}

/// Independently checks an invariant and streams each checked UNSAT query to
/// `evidence_sink`. SAT feasibility and invalid-candidate queries are not
/// emitted. The proof body is released after the callback returns.
pub fn certify_direct_pdr_invariant_with_evidence<F>(
    module: &TIRModule,
    property_name: &str,
    invariant: &PdrInvariant,
    maximum_queries: usize,
    limits: SolveLimits,
    mut evidence_sink: F,
) -> Result<PdrCertificationResult, BmcError>
where
    F: FnMut(PdrCertificateEvidence) -> Result<(), String>,
{
    certify_direct_pdr_invariant_impl(
        module,
        property_name,
        invariant,
        maximum_queries,
        limits,
        Some(&mut evidence_sink),
    )
}

fn certify_direct_pdr_invariant_impl(
    module: &TIRModule,
    property_name: &str,
    invariant: &PdrInvariant,
    maximum_queries: usize,
    limits: SolveLimits,
    mut evidence_sink: Option<&mut EvidenceSink<'_>>,
) -> Result<PdrCertificationResult, BmcError> {
    if maximum_queries == 0 {
        return Err(BmcError::new(
            "PDR certification query limit must be positive",
        ));
    }
    validate_module(module, 1)?;
    if module
        .properties
        .iter()
        .any(|candidate| candidate.kind == "assume")
    {
        return Err(BmcError::new(
            "direct PDR certification does not yet encode environment assumptions",
        ));
    }
    let property = module
        .properties
        .iter()
        .find(|property| property.name == property_name)
        .ok_or_else(|| BmcError::new(format!("unknown property '{property_name}'")))?;
    validate_property(module, property, false)?;
    if module.next_state_equations.is_empty() {
        return Err(BmcError::new(
            "PDR certification requires at least one state bit",
        ));
    }
    let state_bits = module
        .next_state_equations
        .iter()
        .try_fold(0_usize, |sum, equation| {
            sum.checked_add(equation.target_width as usize)
        })
        .ok_or_else(|| BmcError::new("PDR state-bit count exceeds platform limits"))?;
    if state_bits > MAX_PDR_STATE_BITS {
        return Err(BmcError::new("PDR state-bit limit reached"));
    }
    let mut literal_count = 0_usize;
    for clause in invariant {
        for literal in clause {
            let index = literal
                .unsigned_abs()
                .checked_sub(1)
                .ok_or_else(|| BmcError::new("PDR invariant contains literal zero"))?
                as usize;
            if index >= state_bits {
                return Err(BmcError::new(
                    "PDR invariant references an unknown state bit",
                ));
            }
            literal_count = literal_count.saturating_add(1);
            if literal_count > MAX_PDR_INVARIANT_LITERALS {
                return Err(BmcError::new("PDR invariant literal limit reached"));
            }
        }
    }

    let initial = QueryBase::new(module, property_name, false, true, false, true)?;
    let free_bad = QueryBase::new(module, property_name, false, false, false, true)?;
    let transition_free = QueryBase::new(module, property_name, true, false, false, true)?;
    let mut result = PdrCertificationResult {
        conclusion: PdrCertificationConclusion::Unknown,
        checked_queries: 0,
        drat_checked_queries: 0,
        failed_obligation: None,
    };

    match check_certificate_query(
        initial.builder.clone(),
        &mut result,
        maximum_queries,
        limits,
        "pdr-initial-feasibility",
        None,
    )? {
        ObligationStatus::Satisfiable => {}
        ObligationStatus::Unsatisfiable => {
            result.conclusion = PdrCertificationConclusion::InconsistentModel;
            result.failed_obligation = Some("initial feasibility".to_owned());
            return Ok(result);
        }
        status @ (ObligationStatus::Unknown | ObligationStatus::ResourceLimited) => {
            return Ok(certification_stop(&result, status).expect("stop status"));
        }
    }

    for (index, clause) in invariant.iter().enumerate() {
        let mut builder = initial.builder.clone();
        let falsified_clause: Vec<_> = clause.iter().map(|literal| -*literal).collect();
        PdrEngine::add_cube(&mut builder, &falsified_clause, &initial.current_state)?;
        match check_certificate_query(
            builder,
            &mut result,
            maximum_queries,
            limits,
            &format!("pdr-initiation-{index:08}"),
            evidence_sink.as_deref_mut(),
        )? {
            ObligationStatus::Unsatisfiable => {}
            ObligationStatus::Satisfiable => {
                result.conclusion = PdrCertificationConclusion::InvalidCandidate;
                result.failed_obligation = Some(format!("initiation clause {}", index + 1));
                return Ok(result);
            }
            status @ (ObligationStatus::Unknown | ObligationStatus::ResourceLimited) => {
                return Ok(certification_stop(&result, status).expect("stop status"));
            }
        }
    }

    for (index, clause) in invariant.iter().enumerate() {
        let mut builder = transition_free.builder.clone();
        PdrEngine::add_invariant(&mut builder, invariant, &transition_free.current_state)?;
        let falsified_clause: Vec<_> = clause.iter().map(|literal| -*literal).collect();
        PdrEngine::add_cube(&mut builder, &falsified_clause, &transition_free.next_state)?;
        match check_certificate_query(
            builder,
            &mut result,
            maximum_queries,
            limits,
            &format!("pdr-consecution-{index:08}"),
            evidence_sink.as_deref_mut(),
        )? {
            ObligationStatus::Unsatisfiable => {}
            ObligationStatus::Satisfiable => {
                result.conclusion = PdrCertificationConclusion::InvalidCandidate;
                result.failed_obligation = Some(format!("consecution clause {}", index + 1));
                return Ok(result);
            }
            status @ (ObligationStatus::Unknown | ObligationStatus::ResourceLimited) => {
                return Ok(certification_stop(&result, status).expect("stop status"));
            }
        }
    }

    let mut safety_builder = free_bad.builder.clone();
    PdrEngine::add_invariant(&mut safety_builder, invariant, &free_bad.current_state)?;
    add_unit(&mut safety_builder, free_bad.property, false)?;
    match check_certificate_query(
        safety_builder,
        &mut result,
        maximum_queries,
        limits,
        "pdr-property-safety",
        evidence_sink,
    )? {
        ObligationStatus::Unsatisfiable => {
            result.conclusion = PdrCertificationConclusion::CertifiedForTir;
        }
        ObligationStatus::Satisfiable => {
            result.conclusion = PdrCertificationConclusion::InvalidCandidate;
            result.failed_obligation = Some("property safety".to_owned());
        }
        status @ (ObligationStatus::Unknown | ObligationStatus::ResourceLimited) => {
            return Ok(certification_stop(&result, status).expect("stop status"));
        }
    }
    Ok(result)
}

/// Regenerate the three aggregate initiation, consecution, and safety queries
/// used by the product PDR certificate format for a direct same-sample
/// assertion. Callers must compare these DIMACS bytes with the saved queries
/// before accepting a proof artifact; a mismatch is outside this encoder's
/// product-parity slice.
pub fn regenerate_product_pdr_obligations(
    module: &TIRModule,
    property_name: &str,
    invariant: &PdrInvariant,
) -> Result<Vec<ProductPdrObligationCnf>, BmcError> {
    validate_module(module, 1)?;
    let property = module
        .properties
        .iter()
        .find(|candidate| candidate.name == property_name)
        .ok_or_else(|| BmcError::new(format!("unknown property '{property_name}'")))?;
    let cover_goal = property.kind == "cover";
    validate_property(module, property, cover_goal)?;
    let direct_sample = property.antecedent.terms.len() == 1
        && property.antecedent.terms[0].delay_from_previous == 0
        && property.antecedent.terms[0].repeat_min == 1
        && property.antecedent.terms[0].repeat_max == 1
        && property.antecedent.automaton.state_count == 2
        && property.antecedent.automaton.start_state == 0
        && property.antecedent.automaton.accepting_state == 1
        && property.antecedent.automaton.transitions.len() == 1
        && property.antecedent.automaton.transitions[0].source_state == 0
        && property.antecedent.automaton.transitions[0].target_state == 1
        && property.antecedent.automaton.transitions[0].delay_cycles == 0
        && property.antecedent.automaton.transitions[0].repeat_min == 1
        && property.antecedent.automaton.transitions[0].repeat_max == 1
        && property.antecedent.terms[0].predicate
            == property.antecedent.automaton.transitions[0].predicate;
    if property.consequent.is_some()
        || !matches!(property.implication.as_str(), "" | "sequence")
        || !direct_sample
        || property.disable_iff.is_some()
        || !property.history_guard_signal.is_empty()
        || !property.antecedent_history_guard_signal.is_empty()
        || !property.consequent_history_guard_signal.is_empty()
        || !module.history_guards.is_empty()
    {
        return Err(BmcError::new(
            "product PDR query regeneration requires a direct same-sample assertion or cover without history guards",
        ));
    }
    let state_bits = module
        .next_state_equations
        .iter()
        .try_fold(0_usize, |sum, equation| {
            sum.checked_add(equation.target_width as usize)
        })
        .ok_or_else(|| BmcError::new("PDR state-bit count exceeds platform limits"))?;
    if state_bits == 0 || state_bits > MAX_PDR_STATE_BITS {
        return Err(BmcError::new("PDR state-bit limit reached"));
    }
    let mut literal_count = 0_usize;
    for clause in invariant {
        for literal in clause {
            let index = literal
                .unsigned_abs()
                .checked_sub(1)
                .ok_or_else(|| BmcError::new("PDR invariant contains literal zero"))?
                as usize;
            if index >= state_bits {
                return Err(BmcError::new(
                    "PDR invariant references an unknown state bit",
                ));
            }
            literal_count = literal_count.saturating_add(1);
            if literal_count > MAX_PDR_INVARIANT_LITERALS {
                return Err(BmcError::new("PDR invariant literal limit reached"));
            }
        }
    }

    let cone = direct_property_cone(module, property_name)?;
    let initial = QueryBase::new(&cone.model, property_name, false, true, true, false)?;
    let mut transition = QueryBase::new(&cone.model, property_name, true, false, true, false)?;
    let mut free_bad = QueryBase::new(&cone.model, property_name, false, false, true, false)?;
    transition.constrain_input_assumptions(&cone.model)?;
    free_bad.constrain_input_assumptions(&cone.model)?;
    let mut obligations = Vec::with_capacity(3);

    let mut initiation = initial.builder;
    add_mapped_invariant_violation(
        &mut initiation,
        invariant,
        &initial.current_state,
        &cone.full_state_positions,
    )?;
    obligations.push(ProductPdrObligationCnf {
        kind: "initiation".to_owned(),
        cnf: initiation.finish(),
    });

    let mut consecution = transition.builder;
    add_mapped_invariant(
        &mut consecution,
        invariant,
        &transition.current_state,
        &cone.full_state_positions,
    )?;
    add_mapped_invariant_violation(
        &mut consecution,
        invariant,
        &transition.next_state,
        &cone.full_state_positions,
    )?;
    obligations.push(ProductPdrObligationCnf {
        kind: "consecution".to_owned(),
        cnf: consecution.finish(),
    });

    add_mapped_invariant(
        &mut free_bad.builder,
        invariant,
        &free_bad.current_state,
        &cone.full_state_positions,
    )?;
    free_bad.encode_product_property(&cone.model, property_name)?;
    let mut safety = free_bad.builder;
    // Safety excludes the asserted predicate's failure or the cover's hit.
    add_unit(&mut safety, free_bad.property, cover_goal)?;
    obligations.push(ProductPdrObligationCnf {
        kind: "safety".to_owned(),
        cnf: safety.finish(),
    });
    Ok(obligations)
}

struct DirectPdrCone {
    model: TIRModule,
    full_state_positions: Vec<usize>,
}

fn direct_property_cone(
    module: &TIRModule,
    property_name: &str,
) -> Result<DirectPdrCone, BmcError> {
    let mut drivers = HashMap::<&str, &q3aformal_model::TypedExpression>::new();
    for equation in module
        .combinational_equations
        .iter()
        .chain(&module.next_state_equations)
    {
        drivers.insert(equation.target.as_str(), &equation.expression);
    }
    let mut pending: Vec<String> = module.clocks.clone();
    pending.extend(
        module
            .signals
            .iter()
            .filter(|signal| signal.role == "initial_predicate")
            .map(|signal| signal.name.clone()),
    );
    for property in module
        .properties
        .iter()
        .filter(|property| property.name == property_name || property.kind == "assume")
    {
        for guard in [
            &property.history_guard_signal,
            &property.antecedent_history_guard_signal,
            &property.consequent_history_guard_signal,
        ] {
            if !guard.is_empty() {
                pending.push(guard.clone());
            }
        }
        for sequence in std::iter::once(&property.antecedent).chain(property.consequent.iter()) {
            for transition in &sequence.automaton.transitions {
                collect_signal_references(&transition.predicate, &mut pending);
            }
        }
        if let Some(disable_iff) = &property.disable_iff {
            collect_signal_references(disable_iff, &mut pending);
        }
    }
    let mut retained = BTreeSet::<String>::new();
    while let Some(name) = pending.pop() {
        if !retained.insert(name.clone()) {
            continue;
        }
        if let Some(expression) = drivers.get(name.as_str()) {
            collect_signal_references(expression, &mut pending);
        }
    }

    let mut full_state_positions = Vec::new();
    let mut full_index = 0_usize;
    for equation in &module.next_state_equations {
        let width = equation.target_width as usize;
        if retained.contains(&equation.target) {
            full_state_positions.extend(full_index..full_index + width);
        }
        full_index = full_index
            .checked_add(width)
            .ok_or_else(|| BmcError::new("PDR state-bit count exceeds platform limits"))?;
    }

    let mut cone = module.clone();
    cone.signals
        .retain(|signal| retained.contains(&signal.name));
    cone.initial_values
        .retain(|initial| retained.contains(&initial.signal));
    cone.properties
        .retain(|property| property.name == property_name || property.kind == "assume");
    cone.combinational_equations
        .retain(|equation| retained.contains(&equation.target));
    cone.next_state_equations
        .retain(|equation| retained.contains(&equation.target));
    Ok(DirectPdrCone {
        model: cone,
        full_state_positions,
    })
}

fn collect_signal_references(
    expression: &q3aformal_model::TypedExpression,
    pending: &mut Vec<String>,
) {
    if expression.kind == "signal" || expression.kind == "history_ref" {
        pending.push(expression.value.clone());
    }
    for operand in &expression.operands {
        collect_signal_references(operand, pending);
    }
}

fn mapped_state_literal(
    literal: Literal,
    state: &[Literal],
    full_state_positions: &[usize],
) -> Result<Literal, BmcError> {
    let full_index = literal
        .unsigned_abs()
        .checked_sub(1)
        .ok_or_else(|| BmcError::new("PDR invariant contains literal zero"))?
        as usize;
    let local_index = full_state_positions
        .binary_search(&full_index)
        .map_err(|_| {
            BmcError::new("PDR invariant refers to a state bit outside the property cone")
        })?;
    let variable = *state
        .get(local_index)
        .ok_or_else(|| BmcError::new("PDR property cone state map is inconsistent"))?;
    Ok(if literal < 0 { -variable } else { variable })
}

fn add_mapped_invariant(
    builder: &mut CnfBuilder,
    invariant: &PdrInvariant,
    state: &[Literal],
    full_state_positions: &[usize],
) -> Result<(), BmcError> {
    for clause in invariant {
        let mapped: Vec<_> = clause
            .iter()
            .map(|literal| mapped_state_literal(*literal, state, full_state_positions))
            .collect::<Result<_, _>>()?;
        builder.add_clause(&mapped)?;
    }
    Ok(())
}

fn add_mapped_invariant_violation(
    builder: &mut CnfBuilder,
    invariant: &PdrInvariant,
    state: &[Literal],
    full_state_positions: &[usize],
) -> Result<(), BmcError> {
    let mut selectors = Vec::with_capacity(invariant.len());
    for clause in invariant {
        let selector = builder.new_variable()?;
        selectors.push(selector);
        for literal in clause {
            let variable = mapped_state_literal(*literal, state, full_state_positions)?;
            builder.add_clause(&[-selector, -variable])?;
        }
    }
    builder.add_clause(&selectors)?;
    Ok(())
}
