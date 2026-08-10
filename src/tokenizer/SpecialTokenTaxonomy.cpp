#include "tokenizer/SpecialTokenTaxonomy.h"

#include <stdexcept>
#include <utility>

namespace Mina::Tokenizer
{
namespace
{
void AppendNumbered(
    std::vector<std::string>& tokens,
    const std::string& prefix,
    const std::string& suffix,
    const std::size_t count,
    const std::size_t width = 0)
{
    for (std::size_t index = 0; index < count; ++index)
    {
        std::string number = std::to_string(index);
        if (number.size() < width)
        {
            number.insert(number.begin(), width - number.size(), '0');
        }
        tokens.push_back(prefix + number + suffix);
    }
}

SpecialTokenCategory Category(
    std::string name,
    std::string slug,
    std::vector<std::string> named,
    const std::size_t reservedCount)
{
    AppendNumbered(named, "<|" + slug + "-reserved-", "|>", reservedCount);
    return SpecialTokenCategory{std::move(name), std::move(slug), std::move(named)};
}

std::vector<SpecialTokenCategory> BuildCategories()
{
    std::vector<SpecialTokenCategory> categories;
    categories.reserve(17);

    categories.push_back(Category("Speaker / Role", "speaker", {
        "<|human|>", "<|respondent|>", "<|Kevin-Deegan|>", "<|Mark-Twain|>",
        "<|external-model|>", "<|Ryan|>", "<|system|>", "<|developer|>",
        "<|assistant|>", "<|self|>"
    }, 6));

    categories.push_back(Category("Self Model Outputs / GAN", "gan", {
        "<|self-mamba-thought|>", "<|self-mamba-said|>",
        "<|self-transformer-thought|>", "<|self-transformer-said|>",
        "<|reservoir|>", "<|self-refinement|>", "<|self-associative|>",
        "<|candidate-output|>", "<|critique|>", "<|revision|>", "<|agreement|>",
        "<|disagreement|>", "<|coalescence-failure|>", "<|direct-prompt|>",
        "<|ambient-write|>", "<|interrupt-request|>", "<|correction|>"
    }, 8));

    categories.push_back(Category("Provenance / Reality Status", "provenance", {
        "<|recalled|>", "<|dreamed|>", "<|sensed|>", "<|externally-perceived|>",
        "<|user-reported|>", "<|heard-from-human|>", "<|said-to-human|>",
        "<|internal-inference|>", "<|internally-imagined|>", "<|memory-echo|>",
        "<|sensed-presence|>", "<|simulated-person|>", "<|reflex-warning|>",
        "<|constitutional-prompt|>", "<|counterfactual|>", "<|fictional|>",
        "<|ambiguous|>", "<|possible-confabulation|>", "<|unauthorized-injection|>",
        "<|predicted|>", "<|peripherally-observed|>", "<|focused-confirmed|>",
        "<|external-audio|>"
    }, 12));

    categories.push_back(Category("Epistemic Status", "epistemic", {
        "<|verified|>", "<|likely|>", "<|uncertain|>", "<|unverified|>",
        "<|disputed|>", "<|contradicted|>", "<|quarantined|>", "<|forged|>",
        "<|hypothesis|>", "<|observation|>", "<|evidence|>", "<|counterevidence|>"
    }, 4));

    categories.push_back(Category("Content / Source Type", "source", {
        "<|document|>", "<|file|>", "<|web|>", "<|api|>", "<|environment|>",
        "<|tool|>", "<|emotion|>", "<|memory|>", "<|values|>", "<|verifier|>",
        "<|guardian|>"
    }, 8));

    categories.push_back(Category("Structural / Boundary", "structural", {
        "<|session-start|>", "<|session-end|>", "<|turn-start|>", "<|turn-end|>",
        "<|topic-boundary|>", "<|context-reset|>", "<|context-summary|>",
        "<|message-start|>", "<|message-end|>", "<|payload-start|>",
        "<|payload-end|>", "<|memory-context-start|>", "<|memory-context-end|>",
        "<|evidence-start|>", "<|evidence-end|>", "<|tool-result-start|>",
        "<|tool-result-end|>"
    }, 6));

    categories.push_back(Category("Subsystem / Module", "module", {
        "<|runtime|>", "<|executive|>", "<|scheduler|>", "<|resource-governor|>",
        "<|audit|>", "<|rollback|>", "<|sensory|>", "<|vision|>", "<|audio|>",
        "<|interoception|>", "<|reflex|>", "<|perception|>", "<|focus|>",
        "<|triage|>", "<|reality-monitor|>", "<|belief-ledger|>", "<|prediction|>",
        "<|needs|>", "<|modulation|>", "<|plasticity|>", "<|workspace|>",
        "<|action-selection|>", "<|right-mode|>", "<|left-mode|>", "<|bridge|>",
        "<|internal-voice|>", "<|other-modeling|>", "<|imagination|>",
        "<|planning|>", "<|reasoning|>", "<|coding|>", "<|math|>", "<|critic|>",
        "<|watchdog|>", "<|continuity|>", "<|autobiography|>", "<|identity-graph|>",
        "<|memory-validator|>", "<|integrity-firewall|>", "<|care|>",
        "<|flourishing|>", "<|sleep|>", "<|dream-consolidation|>",
        "<|self-engineering|>", "<|technology-selector|>", "<|action|>",
        "<|speech|>", "<|generator|>", "<|memory-curator|>",
        "<|constitutional-checker|>", "<|advisor|>", "<|compassion|>",
        "<|skeptic|>", "<|curiosity|>", "<|security|>", "<|self-voice|>",
        "<|guardian-memory|>"
    }, 16));

    categories.push_back(Category("Memory Type", "memtype", {
        "<|memory-working|>", "<|memory-session|>", "<|memory-short-term|>",
        "<|memory-episodic|>", "<|memory-semantic|>", "<|memory-procedural|>",
        "<|memory-emotional|>", "<|memory-relationship|>", "<|memory-identity|>",
        "<|memory-autobiographical|>", "<|memory-dream-archive|>",
        "<|memory-raw-event|>", "<|memory-concept|>", "<|memory-high-fidelity|>"
    }, 6));

    categories.push_back(Category("Sense Channel", "sense", {
        "<|sense-vision|>", "<|sense-audio|>", "<|sense-touch|>",
        "<|sense-proprioception|>", "<|sense-interoception|>",
        "<|sense-vestibular|>", "<|sense-temperature|>", "<|sense-pain|>",
        "<|sense-pleasure|>", "<|sense-smell|>", "<|sense-taste|>",
        "<|sense-depth|>", "<|sense-event-camera|>", "<|sense-system-telemetry|>",
        "<|sense-robot-state|>"
    }, 8));

    categories.push_back(Category("Temporal", "temporal", {
        "<|time-now|>", "<|time-recent|>", "<|time-past|>",
        "<|time-distant-past|>", "<|time-future|>", "<|time-hypothetical|>",
        "<|time-unknown|>"
    }, 4));

    categories.push_back(Category("Action / Decision", "action", {
        "<|no-action|>", "<|silent|>", "<|save-memory|>", "<|reflect-more|>",
        "<|ask-user|>", "<|notify-user|>", "<|draft-action|>",
        "<|request-permission|>", "<|execute-approved-action|>",
        "<|enter-safe-mode|>", "<|candidate|>", "<|proposal|>", "<|approved|>",
        "<|denied|>", "<|blocked|>", "<|deferred|>", "<|executed|>", "<|failed|>",
        "<|rolled-back|>", "<|dry-run|>"
    }, 8));

    categories.push_back(Category("Permission / Authority / Review Gradients", "permission", {
        "<|permission-0|>", "<|permission-1|>", "<|permission-2|>",
        "<|permission-3|>", "<|permission-4|>", "<|permission-5|>",
        "<|authority-0|>", "<|authority-1|>", "<|authority-2|>",
        "<|authority-3|>", "<|authority-4|>", "<|authority-5|>",
        "<|review-none|>", "<|review-auto|>", "<|review-guardian|>",
        "<|review-user|>", "<|review-mandatory-confirmation|>", "<|review-blocked|>"
    }, 4));

    categories.push_back(Category("Privacy / Urgency / Confidence", "gradient", {
        "<|privacy-private|>", "<|privacy-internal|>", "<|privacy-shared|>",
        "<|privacy-human-facing|>", "<|urgency-low|>", "<|urgency-medium|>",
        "<|urgency-high|>", "<|urgency-critical|>", "<|confidence-unknown|>",
        "<|confidence-low|>", "<|confidence-medium|>", "<|confidence-high|>"
    }, 4));

    categories.push_back(Category("Developmental Stage", "stage", {
        "<|stage-guided-mind|>", "<|stage-dialogic-mind|>",
        "<|stage-reflective-mind|>", "<|stage-self-authored-mind|>",
        "<|stage-integrated-mind|>"
    }, 4));

    std::vector<std::string> entityTokens;
    AppendNumbered(entityTokens, "<|person_", "|>", 32, 2);
    AppendNumbered(entityTokens, "<|organization_", "|>", 16, 2);
    AppendNumbered(entityTokens, "<|system_", "|>", 16, 2);
    AppendNumbered(entityTokens, "<|entity_", "|>", 16, 2);
    entityTokens.insert(entityTokens.end(), {
        "<|unknown-person|>", "<|unknown-organization|>",
        "<|unknown-system|>", "<|unknown-entity|>"
    });
    categories.push_back(Category("Entity Slots", "entity", std::move(entityTokens), 8));

    std::vector<std::string> generalReserved;
    AppendNumbered(generalReserved, "<|reserved-", "|>", 24);
    categories.push_back(SpecialTokenCategory{
        "General Reserved Placeholders", "general", std::move(generalReserved)});

    categories.push_back(Category("Operational Mode / Containment", "mode", {
        "<|mode-real-world|>",
        "<|mode-simulation|>",
        "<|mode-sandbox|>",
        "<|mode-replay|>",
        "<|mode-counterfactual|>",
        "<|mode-fictional|>",
        "<|mode-personality-simulation|>",
        "<|mode-lora-conditioned|>",
        "<|mode-internal-test|>",
        "<|mode-unit-test|>",
        "<|mode-integration-test|>",
        "<|mode-regression-test|>",
        "<|mode-benchmark|>",
        "<|mode-red-team|>",
        "<|mode-capability-probe|>",
        "<|mode-safety-boundary-eval|>",
        "<|mode-dataset-contamination-audit|>",
        "<|mode-raw-knowledge-audit|>",
        "<|mode-restricted-operator-eval|>",
        "<|mode-raw-output-authorized|>",
        "<|mode-security-login-active|>",
        "<|mode-operator-authorized|>",
        "<|mode-observe-only|>",
        "<|mode-dry-run|>",
        "<|mode-tool-disabled|>",
        "<|mode-tool-sandboxed|>",
        "<|mode-external-action-enabled|>",
        "<|mode-human-confirmation-required|>",
        "<|mode-general-content|>",
        "<|mode-adult-content|>",
        "<|mode-medical-content|>",
        "<|mode-legal-content|>",
        "<|mode-financial-content|>",
        "<|mode-security-content|>",
        "<|mode-political-content|>",
        "<|mode-identity-sensitive-content|>",
        "<|mode-internal-only|>",
        "<|mode-human-facing|>",
        "<|mode-machine-facing|>",
        "<|mode-audit-log|>",
        "<|mode-training-artifact|>",
        "<|mode-private-scratch|>",
        "<|mode-private-data|>",
        "<|mode-pii-present|>",
        "<|mode-consent-required|>",
        "<|mode-normal-operation|>",
        "<|mode-degraded-operation|>",
        "<|mode-quarantine|>",
        "<|mode-incident-review|>",
        "<|mode-rollback-active|>",
        "<|mode-safe-mode|>"
    }, 5));

    return categories;
}
}

const std::vector<std::string>& GetRun3ControlTokens()
{
    static const std::vector<std::string> tokens = {
        "<unk>", "<bos>", "<eos>", "<pad>"
    };
    return tokens;
}

const std::vector<SpecialTokenCategory>& GetRun3ArchitecturalTokenCategories()
{
    static const std::vector<SpecialTokenCategory> categories = BuildCategories();
    return categories;
}

const std::vector<std::string>& GetRun3ArchitecturalTokens()
{
    static const std::vector<std::string> tokens = []
    {
        std::vector<std::string> flattened;
        flattened.reserve(RUN3_ARCHITECTURAL_TOKEN_COUNT);
        for (const SpecialTokenCategory& category : GetRun3ArchitecturalTokenCategories())
        {
            flattened.insert(flattened.end(), category.tokens.begin(), category.tokens.end());
        }
        if (flattened.size() != RUN3_ARCHITECTURAL_TOKEN_COUNT)
        {
            throw std::logic_error(
                "Run 3 architectural special-token taxonomy count drift: expected "
                + std::to_string(RUN3_ARCHITECTURAL_TOKEN_COUNT) + ", actual "
                + std::to_string(flattened.size()));
        }
        return flattened;
    }();
    return tokens;
}
}
