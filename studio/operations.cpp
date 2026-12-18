#include "studio/imports.hpp"
#include "play/imports.hpp"
#include <worldloom/sdk/v1/studio.hpp>
#include "models/construction.hpp"

namespace worldloom::apps::construction {
using namespace core;
using namespace kernel;
using namespace package;

void Projected(RuntimeWorld& sess,const WorldSnapshot& snap) {
    // Unify package-world NPC cognition (beliefs & memories) into Studio subsystems inspector
    if (View(sess).definition_session) {
        for (const auto& [eid, est] : snap.entities) {
            const auto ct = est.fields.find(package::construction::GenericWorldFields::kClassTag);
            if (ct == est.fields.end() || !std::holds_alternative<std::string>(ct->second.StorageValue())) continue;
            if (std::get<std::string>(ct->second.StorageValue()) != "npc") continue;
            if (const auto bv = est.fields.find(package::construction::GenericWorldFields::kBeliefsJson);
                bv != est.fields.end() && std::holds_alternative<std::string>(bv->second.StorageValue())) {
                narrative::EpistemicBeliefStore bs;
                if (bs.DeserializeFromJson(std::get<std::string>(bv->second.StorageValue()))) {
                    Studio().SetBeliefs(sess,eid.value,std::move(bs));
                }
            }
            if (const auto mv = est.fields.find(package::construction::GenericWorldFields::kMemoriesJson);
                mv != est.fields.end() && std::holds_alternative<std::string>(mv->second.StorageValue())) {
                narrative::DynamicAgentMemoryStore ms;
                if (ms.DeserializeFromJson(std::get<std::string>(mv->second.StorageValue()))) {
                    Studio().SetMemories(sess,eid.value,std::move(ms));
                }
            }
        }
    }
}

external::WorldHttpApiResponse Coordinate(WorldOperation& operation) {
    auto& source=operation.source;
    auto* sess=&source;
    const auto actor_id=operation.actor;
    const auto& bound_player_name=operation.participant;
    const auto& payload_doc=operation.payload;
    const auto& doc=operation.request;
    auto* source_debit=operation.receipt;
    auto* rt = View(source).ActiveRuntime();
    if (operation.persistence_failed.load() || (!operation.directory.empty() && std::filesystem::exists(operation.directory / "pair.pending")))
        return Runtime().Failure(503, "A durable transfer requires recovery", "persistence_failed");
    std::string target_wkey;
    (void)common_detail::ReadString(payload_doc, "target_world", target_wkey);
    if (target_wkey.empty()) (void)common_detail::ReadString(doc, "target_world", target_wkey);
    auto* dest_sess = operation.target(target_wkey);
    if (!dest_sess || !View(*dest_sess).ActiveRuntime() || !View(*dest_sess).definition_session || !package::construction::Context(View(*dest_sess).generic_shared)) {
        return Runtime().Failure(404, "Target portal world not found: " + target_wkey, "not_found");
    }
    if (!operation.allowed(*dest_sess))
        return Runtime().Failure(403, "Target world interaction is outside the granted scope", "forbidden");
    if (dest_sess == sess) {
        return Runtime().Failure(400, "Target portal world must differ from current world");
    }
    std::string pname = bound_player_name;
    if (pname.empty()) (void)common_detail::ReadString(payload_doc, "player", pname);
    if (pname.empty()) {
        if (const auto nv = rt->ReadField(PersistentIdentity{actor_id}, package::construction::GenericWorldFields::kName)) {
            if (const auto* ns = std::get_if<std::string>(&nv->StorageValue())) pname = *ns;
        }
    }
    if (pname.empty()) return Runtime().Failure(400, "player name required for portal_transfer");

    // Flush kinematic pose on source before portal transition
    if (actor_id != 0 && View(*sess).kinematics.FlushActorPoseToRuntime(actor_id, *rt, Runtime().NowMonotonicMs())) {
        operation.persist(*sess);
    }

    auto* dst_rt = View(*dest_sess).ActiveRuntime();
    std::string req_meaning;
    std::uint64_t req_item_id = 0;
    std::uint64_t req_count = 1;
    (void)common_detail::ReadString(payload_doc, "meaning", req_meaning);
    if ((Member(payload_doc, "item_id") && (!Runtime().ReadU64Any(payload_doc, "item_id", req_item_id) || req_item_id > 65535u)) ||
        (Member(payload_doc, "count") && (!Runtime().ReadU64Any(payload_doc, "count", req_count) || req_count == 0 ||
         req_count > static_cast<u64>((std::numeric_limits<i64>::max)()))))
        return Runtime().Failure(400, "Invalid portal item or count");
    std::string key;
    if (!common_detail::ReadString(payload_doc, "idempotency_key", key))
        (void)common_detail::ReadString(doc, "idempotency_key", key);
    std::string transfer_id;
    bool replay = false;
    if (key.empty()) {
        transfer_id = "xfer-" + std::to_string(View(*sess).next_action_req_seq++) + "-" + std::to_string(Runtime().NowMonotonicMs());
    } else {
        const auto hash_parts = [](Value::Array parts) {
            return Sha256::HashPrefixedHex(Runtime().SerializeCompactJson(Value(std::move(parts)))).substr(7);
        };
        const std::string prefix = "xfer-" + hash_parts({Value(View(*sess).world_key), Value(pname), Value(key)}) + ".";
        transfer_id = prefix + hash_parts({Value(View(*dest_sess).world_key), Value(req_meaning),
                                           Runtime().MakeDecimalU64(req_item_id), Runtime().MakeDecimalU64(req_count)});
        const auto ledger = [](const WorldSnapshot& snapshot) {
            const auto field = snapshot.ReadField(PersistentIdentity{10}, package::construction::GenericWorldFields::kPortalLedgerCsv);
            const auto* text = field ? std::get_if<std::string>(&field->StorageValue()) : nullptr;
            return "," + (text ? *text : std::string{}) + ",";
        };
        const auto source_ledger = ledger(rt->Snapshot());
        const bool debited = source_ledger.find("," + transfer_id + ",") != std::string::npos;
        if (!debited && source_ledger.find("," + prefix) != std::string::npos)
            return Runtime().Failure(409, "Portal idempotency key already used with different parameters", "conflict");
        const bool credited = ledger(dst_rt->Snapshot()).find("," + transfer_id + ",") != std::string::npos;
        if (debited != credited)
            return Runtime().Failure(409, "World checkpoints disagree on this transfer", "conflict");
        replay = debited;
    }
    if (req_item_id != 0 && View(*sess).generic_shared && package::construction::Context(View(*sess).generic_shared)->catalog) {
        const auto* item = package::construction::Context(View(*sess).generic_shared)->catalog->FindItem(static_cast<u16>(req_item_id));
        if (!item || item->meaning.empty() || (!req_meaning.empty() && req_meaning != item->meaning))
            return Runtime().Failure(400, "Source item has no matching portal meaning");
        req_meaning = item->meaning;
    }

    // If caller didn't specify an item, auto-detect a portable semantic item in source inventory if present
    const auto src_before = rt->Snapshot();
    if (!replay && req_meaning.empty() && req_item_id == 0 && src_before.relations.IsPresent() && src_before.relations.Get()) {
        const auto src_pid = Runtime().FindPlayerEntityByName(Studio().Live(*sess),src_before, pname);
        if (src_pid.IsValid()) {
            for (const auto& [_, rf] : src_before.relations.Get()->facts) {
                if (rf.closed.has_value() || rf.IsCancelled()) continue;
                if (rf.spec.type.type_id != package::construction::GenericWorldRelations::kRelContains.type_id) continue;
                PersistentIdentity holder{}, item_e{};
                for (const auto& ep : rf.spec.endpoints) {
                    if (ep.role_id == 1) holder = ep.entity;
                    else if (ep.role_id == 2) item_e = ep.entity;
                }
                if (holder != src_pid || !item_e.IsValid()) continue;
                const auto mv = src_before.ReadField(item_e, package::construction::GenericWorldFields::kItemMeaning);
                if (mv && std::holds_alternative<std::string>(mv->StorageValue())) {
                    const auto& ms = std::get<std::string>(mv->StorageValue());
                    if (!ms.empty() && View(*dest_sess).generic_shared && package::construction::Context(View(*dest_sess).generic_shared)->catalog &&
                        package::construction::Context(View(*dest_sess).generic_shared)->catalog->FindItemByMeaning(ms) != nullptr) {
                        req_meaning = ms;
                        break;
                    }
                }
            }
        }
    }

    if (!req_meaning.empty() && (!View(*dest_sess).generic_shared || !package::construction::Context(View(*dest_sess).generic_shared)->catalog ||
        !package::construction::Context(View(*dest_sess).generic_shared)->catalog->FindItemByMeaning(req_meaning)))
        return Runtime().Failure(400, "Destination does not accept this item meaning");

    const auto dst_before_join = dst_rt->Snapshot();
    const auto join_destination = [&]() -> std::optional<ActionReceipt> {
        if (Runtime().FindPlayerEntityByName(Studio().Live(*dest_sess),dst_before_join, pname).IsValid()) return std::nullopt;
        const Value payload(Value::Object{{"op", Value{"join"}}, {"player", Value{pname}}});
        ActionRequest join;
        join.address = dst_rt->GetAddress();
        join.actor=PersistentIdentity{View(*dest_sess).definition_session->WorldDefinition().authority};
        join.rule_id = package::construction::GenericWorldRuleIds::kJoinOrMove;
        join.request_id = View(*dest_sess).next_action_req_seq++;
        join.parameters = Runtime().EncodePackageOpParams(Runtime().SerializeCompactJson(payload));
        return Runtime().SubmitSessionAction(Studio().Live(*dest_sess), join);
    };
    if (!replay && !req_meaning.empty()) {
        Value::Object debit;
        common_detail::PutField(debit, "op", Value{"debit"});
        common_detail::PutField(debit, "player", Value{pname});
        common_detail::PutField(debit, "transfer_id", Value{transfer_id});
        common_detail::PutField(debit, "meaning", Value{req_meaning});
        common_detail::PutField(debit, "count", Runtime().MakeDecimalU64(req_count));
        const auto submit_portal = [&](HostedWorldSession& world, const Value::Object& payload) {
            ActionRequest req;
            req.address = View(world).ActiveRuntime()->GetAddress();
            req.actor=PersistentIdentity{View(world).definition_session->WorldDefinition().authority};
            req.rule_id = package::construction::GenericWorldRuleIds::kPortalTransfer;
            req.request_id = View(world).next_action_req_seq++;
            req.parameters = Runtime().EncodePackageOpParams(Runtime().SerializeCompactJson(Value(payload)));
            return Runtime().SubmitSessionAction(Studio().Live(world), req);
        };
        const auto src_checkpoint = rt->ExportCheckpoint();
        const auto dst_checkpoint = dst_rt->ExportCheckpoint();
        const auto debit_receipt = submit_portal(*sess, debit);
        if (!debit_receipt.Succeeded())
            return Runtime().Failure(400, "Portal debit failed: " + debit_receipt.reason);
        auto receipt = join_destination().value_or(debit_receipt);
        if (receipt.Succeeded()) {
            Runtime().UpsertField(debit, "op", Value{"credit"});
            receipt = submit_portal(*dest_sess, debit);
        }
        AtomicFileWriteResult decision;
        const auto decision_file = operation.directory / "pair.pending";
        if (receipt.Succeeded() && !operation.directory.empty()) {
            const auto arrival=dst_rt->ExportCheckpoint();
            decision = Studio().WritePairDecision(decision_file,rt->ExportCheckpoint(),&arrival,{});
        }
        if (!receipt.Succeeded() || (decision.error_code != ErrorCode::SUCCESS && !decision.replaced)) {
            std::string src_error, dst_error;
            const bool src_bound = operation.bound(rt);
            const bool dst_bound = operation.bound(dst_rt);
            const auto src_rc = View(*sess).definition_session->RestoreCheckpointChecked(src_checkpoint, &src_error);
            const auto dst_rc = View(*dest_sess).definition_session->RestoreCheckpointChecked(dst_checkpoint, &dst_error);
            if (src_rc == ErrorCode::SUCCESS) operation.rebind(*sess, src_bound);
            if (dst_rc == ErrorCode::SUCCESS) operation.rebind(*dest_sess, dst_bound);
            if (src_rc != ErrorCode::SUCCESS || dst_rc != ErrorCode::SUCCESS)
                return Runtime().Failure(500, "Portal rollback failed: " + src_error + " " + dst_error);
            if (decision.error_code != ErrorCode::SUCCESS) return Runtime().Failure(503, "Transfer decision could not be saved", "persistence_failed");
            return Runtime().Failure(400, "Portal destination rejected transfer: " + receipt.reason);
        }
        if (source_debit) *source_debit = debit_receipt;
        const auto src_after = rt->Snapshot();
        const auto dst_after = dst_rt->Snapshot();
        if (View(*sess).projection) View(*sess).projection->SyncFromSnapshot(src_after);
        if (View(*dest_sess).projection) View(*dest_sess).projection->SyncFromSnapshot(dst_after);
        if (!operation.directory.empty()) {
            if (decision.error_code != ErrorCode::SUCCESS) {
                operation.persistence_failed.store(true);
                return Runtime().Failure(503, "Transfer decision awaits durable recovery", "persistence_failed");
            }
            operation.delta(*sess, src_before, src_after);
            operation.delta(*dest_sess, dst_before_join, dst_after);
            if (!Studio().RetirePairDecision(decision_file)) {
                operation.persistence_failed.store(true);
                return Runtime().Failure(503, "Transfer applied; recovery decision still pending", "persistence_failed");
            }
        }
    } else if (!replay) {
        const auto join = join_destination();
        if (join && !join->Succeeded())
            return Runtime().Failure(400, "Portal destination rejected arrival: " + join->reason);
        if (join) {
            const auto after = dst_rt->Snapshot();
            if (View(*dest_sess).projection) View(*dest_sess).projection->SyncFromSnapshot(after);
            operation.delta(*dest_sess, dst_before_join, after);
        }
    }
    operation.record(
        "portal_2pc:" + View(*sess).world_key + "->" + View(*dest_sess).world_key + ":" + transfer_id);

    Value::Object out;
    common_detail::PutField(out, "ok", Value{true});
    common_detail::PutField(out, "world_key", Value{View(*sess).world_key});
    common_detail::PutField(out, "target_world", Value{View(*dest_sess).world_key});
    common_detail::PutField(out, "transfer_id", Value{transfer_id});
    common_detail::PutField(out, "transferred_item", Value{replay || !req_meaning.empty()});
    common_detail::PutField(out, "effects_applied", Value{rt->GetRevision() != src_before.revision || dst_rt->GetRevision() != dst_before_join.revision});
    if (!req_meaning.empty()) common_detail::PutField(out, "transferred_meaning", Value{req_meaning});
    common_detail::PutField(out, "state", Value{"COMPLETED"});
    return Runtime().JsonResponse(200, common_detail::MakeObject(std::move(out)));
}

} // namespace worldloom::apps::construction
