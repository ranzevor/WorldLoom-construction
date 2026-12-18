#pragma once

#include <worldloom/core/common_schema.hpp>
#include <worldloom/core/json.hpp>
#include <worldloom/narrative/goap_action_planner.hpp>

#include <algorithm>
#include <charconv>
#include <limits>
#include <string_view>
#include <map>
#include <set>
#include <cmath>
#include <utility>

namespace worldloom::package::construction::resident {

using core::Value;
using core::u32;
using core::u64;
using core::i64;
using kernel::PropertyValue;
using narrative::GoapState;
using narrative::GoapActionDef;
using narrative::GoapCondition;

struct Observation {
    i64 time{},trust{};
    double health{},day{};
    bool housed{},awakened{};
    std::string weather;
};

struct Decision {
    std::string goal,plan,action,reply;
    Value state;
    bool due{},reached{};
    u32 expansions{};
};

class Policy {
    enum : u64 { Time=1,Trust,Health,Day,Housed,Awakened,Weather,FirstVariable };
    struct Variable {
        std::string name;
        double initial{},low{},high{},change{};
    };
    struct Goal {
        std::string title;
        std::vector<GoapCondition> when,require;
    };
    struct Response {
        std::string line;
        std::vector<GoapCondition> when;
    };
    using Object=Value::Object;
    using Array=Value::Array;
    std::vector<Variable> variables_;
    std::map<std::string,u64> keys_{{"time",Time},{"trust",Trust},{"health",Health},{"day",Day},
        {"housed",Housed},{"awakened",Awakened},{"weather",Weather}};
    std::vector<Goal> goals_;
    std::vector<Response> responses_;
    std::vector<GoapActionDef> choices_;
    std::string role_;
    i64 interval_{1};
    u32 budget_{256};
    static bool Bad(std::string& error,std::string reason) {error=std::move(reason);return false;}
    static std::string Text(const Value& item,const char* field) {
        const auto* value=core::Member(item,field);
        const auto* text=value?std::get_if<std::string>(&value->data):nullptr;
        return text?*text:"";
    }
    static bool Fields(const Value& item,std::initializer_list<std::string_view> keys) {
        const auto* object=std::get_if<Object>(&item.data);
        return object && std::all_of(object->begin(),object->end(),[&](const auto& field) {
            return std::find(keys.begin(),keys.end(),field.first)!=keys.end();
        });
    }
    static bool Name(const std::string& name,std::size_t length=96) {
        return name.find_first_not_of(" \r\n\t")!=name.npos && core::ValidUtf8(name,length);
    }
    static const Array* List(const Value& row,const char* name) {
        const auto* value=core::Member(row,name);
        static const Array empty;
        return value?std::get_if<Array>(&value->data):&empty;
    }
    static bool Real(const Value& value,double& number) {
        const auto* decimal=std::get_if<core::Decimal>(&value.data);
        if (!decimal) return false;
        const auto* last=decimal->text.data()+decimal->text.size();
        const auto result=std::from_chars(decimal->text.data(),last,number);
        return result.ptr==last && result.ec==std::errc{} && std::isfinite(number);
    }
    static bool Numeric(const Value& item,const char* name,double& value) {
        const auto* field=core::Member(item,name);
        return field && Real(*field,value);
    }
    static bool Whole(const Value& item,const char* name,i64& value) {
        const auto* field=core::Member(item,name);
        const auto* number=field?std::get_if<core::Decimal>(&field->data):nullptr;
        return number && core::ParseJsonInteger(number->text,value);
    }
    static bool Literal(u64 key,const Value& raw,PropertyValue& result) {
        if (key==Weather) {
            const auto* word=std::get_if<std::string>(&raw.data);
            if (!word || !Name(*word)) return false;
            result=PropertyValue(*word);
        } else if (key==Awakened || key==Housed) {
            const auto* flag=std::get_if<bool>(&raw.data);
            if (!flag) return false;
            result=PropertyValue(*flag);
        } else if (key==Time || key==Trust) {
            const auto* number=std::get_if<core::Decimal>(&raw.data);
            i64 n{};
            if (!number || !core::ParseJsonInteger(number->text,n)) return false;
            result=PropertyValue(n);
        } else {
            double n{};
            if (!Real(raw,n)) return false;
            result=PropertyValue(n);
        }
        return true;
    }

    bool Conditions(const Value& row,const char* name,std::vector<GoapCondition>& out,bool required=false) const {
        using Op=narrative::GoapCompareOp;
        static const std::map<std::string,Op> ops{{"eq",Op::EQ},{"ne",Op::NE},{"lt",Op::LT},{"lte",Op::LE},
                                                  {"gt",Op::GT},{"gte",Op::GE}};
        const auto* list=List(row,name);
        if (!list || list->size()>32 || (required && list->empty())) return false;
        for (const auto& item:*list) {
            const auto field=keys_.find(Text(item,"field"));
            const auto op=ops.find(Text(item,"op"));
            const auto* value=core::Member(item,"value");
            if (!Fields(item,{"field","op","value"}) || field==keys_.end() || op==ops.end() || !value) return false;
            auto& condition=out.emplace_back();
            condition.key=field->second;
            condition.op=op->second;
            if (!Literal(condition.key,*value,condition.expected) ||
                (!condition.expected.IsNumeric() && condition.op!=Op::EQ && condition.op!=Op::NE)) return false;
        }
        return true;
    }
    static bool Meets(const GoapState& state,const std::vector<GoapCondition>& criteria) {
        return std::all_of(criteria.begin(),criteria.end(),[&](const auto& condition){return condition.Evaluate(state);});
    }
public:
    const std::string& Role() const noexcept {return role_;}

    bool Read(const Value& config,std::string& error) {
        role_=Text(config,"role");
        const auto* variables=List(config,"variables");
        const auto* goals=List(config,"goals");
        const auto* actions=List(config,"actions");
        const auto* responses=List(config,"replies");
        i64 limit=budget_;
        if (!Fields(config,{"role","interval","budget","variables","goals","actions","replies"}) || !Name(role_) ||
            !variables || variables->size()>48 || !goals || goals->size()>32 || !actions || actions->size()>64 ||
            !responses || responses->size()>128 ||
            (core::Member(config,"interval") && (!Whole(config,"interval",interval_) || interval_<=0)) ||
            (core::Member(config,"budget") && (!Whole(config,"budget",limit) || limit<1 || limit>8192)) ||
            (goals->empty()!=actions->empty()) || (responses->empty() && goals->empty() && variables->empty()))
            return Bad(error,"居民行为需要职业标识、正间隔、有效的搜索上限以及变量、决策或对话");
        budget_=static_cast<u32>(limit);
        for (const auto& item:*variables) {
            const auto key=static_cast<u64>(FirstVariable)+variables_.size();
            auto& entry=variables_.emplace_back();
            entry.name=Text(item,"name");
            if (!Fields(item,{"name","initial","min","max","change"}) ||
                !Name(entry.name) || !keys_.emplace(entry.name,key).second ||
                !Numeric(item,"initial",entry.initial) || !Numeric(item,"min",entry.low) || !Numeric(item,"max",entry.high) ||
                entry.low>entry.initial || entry.high<entry.initial || entry.low>=entry.high ||
                (core::Member(item,"change") && !Numeric(item,"change",entry.change)))
                return Bad(error,"居民变量需要独立名称、取值上下界及范围内的初始值");
        }
        std::set<std::string> labels;
        for (const auto& item:*goals) {
            auto& goal=goals_.emplace_back();
            goal.title=Text(item,"title");
            if (!Fields(item,{"title","when","require"}) || !Name(goal.title) || !labels.insert(goal.title).second ||
                !Conditions(item,"when",goal.when) || !Conditions(item,"require",goal.require,true))
                return Bad(error,"居民目标需要独立名称、有效条件和达成判据");
        }
        labels.clear();
        for (const auto& item:*actions) {
            auto& action=choices_.emplace_back();
            action.name=Text(item,"name");
            action.action_id=static_cast<u32>(choices_.size());
            const auto* changes=List(item,"changes");
            double cost{};
            if (!Fields(item,{"name","cost","when","changes"}) || !Name(action.name) ||
                action.name.find(',')!=std::string::npos || !labels.insert(action.name).second ||
                !changes || changes->empty() || changes->size()>48 || !Numeric(item,"cost",cost) ||
                !(cost>0) || cost>1e9 || !Conditions(item,"when",action.preconditions))
                return Bad(error,"居民行动需要独立名称、有效前提、正成本和明确的状态变化");
            action.cost=static_cast<float>(cost);
            if (!action.cost) return Bad(error,"行动成本太小");
            std::set<u64> fields;
            for (const auto& change:*changes) {
                const auto key=keys_.find(Text(change,"field"));
                const auto op=Text(change,"op");
                double value{};
                if (!Fields(change,{"field","op","value"}) || key==keys_.end() || key->second<FirstVariable ||
                    !fields.insert(key->second).second || (op!="set" && op!="add") || !Numeric(change,"value",value))
                    return Bad(error,"居民行动只能改变已声明的个人变量，每项属性最多设置一次");
                action.effects.push_back({key->second,op=="set"?kernel::MutationOp::SET:kernel::MutationOp::ADD,
                    PropertyValue(value)});
            }
        }
        for (const auto& item:*responses) {
            auto& reply=responses_.emplace_back();
            reply.line=Text(item,"text");
            if (!Fields(item,{"text","when"}) || !Name(reply.line,2048) || !Conditions(item,"when",reply.when))
                return Bad(error,"回应需要可用的条件和原文");
        }
        return true;
    }

    bool Decide(const Observation& visible,const std::string& previous,bool speaking,Decision& out,std::string& error) const {
        Value saved;
        if (!previous.empty() && (core::ParseJson(previous,saved)!=core::JsonError::NONE ||
            !std::holds_alternative<Object>(saved.data))) return Bad(error,"无法读取已保存的居民状态");
        const bool same=Text(saved,"role")==role_;
        const auto* values=same?core::Member(saved,"values"):nullptr;
        i64 last{};
        if (!speaking && same && Whole(saved,"last",last) && visible.time>=last &&
            static_cast<u64>(visible.time)-static_cast<u64>(last)<static_cast<u64>(interval_))
            return true;
        GoapState state{{Time,PropertyValue(visible.time)},{Trust,PropertyValue(visible.trust)},
            {Health,PropertyValue(visible.health)},{Day,PropertyValue(visible.day)},
            {Housed,PropertyValue(visible.housed)},{Awakened,PropertyValue(visible.awakened)},
            {Weather,PropertyValue(visible.weather)}};
        u64 key=FirstVariable;
        for (const auto& variable:variables_) {
            double initial=variable.initial;
            if (const auto* raw=values?core::Member(*values,variable.name):nullptr) {
                if (!Real(*raw,initial) || initial<variable.low || initial>variable.high)
                    return Bad(error,"居民变量超出当前声明范围 "+variable.name);
            }
            const auto n=speaking?initial:std::clamp(initial+variable.change,variable.low,variable.high);
            state.emplace(key++,PropertyValue(n));
        }
        if (speaking) {
            for (const auto& entry:responses_) if (Meets(state,entry.when)) {
                out.reply=entry.line;
                break;
            }
            return true;
        }
        out.due=true;
        const auto admissible=[&](const GoapState& next) {
            u64 index=FirstVariable;
            for (const auto& variable:variables_) {
                const auto n=std::get<double>(next.at(index++).StorageValue());
                if (!std::isfinite(n) || n<variable.low || n>variable.high) return false;
            }
            return true;
        };
        Array steps;
        std::string status="idle";
        for (const auto& goal:goals_) {
            if (!Meets(state,goal.when) || Meets(state,goal.require)) continue;
            out.goal=goal.title;
            const auto plan=narrative::DynamicGoapPlanner::Plan(state,goal.require,choices_,budget_,admissible,budget_);
            out.expansions=plan.expanded_nodes;
            if (!plan.success || plan.steps.empty()) {
                status=plan.limited?"budget":"blocked";
                break;
            }
            status="acting";
            for (const auto& step:plan.steps) {
                if (!out.plan.empty()) out.plan.push_back(',');
                out.plan+=step.name;
                steps.emplace_back(step.name);
            }
            const auto& action=choices_.at(plan.steps.front().action_id-1);
            auto next=narrative::DynamicGoapPlanner::TryEffect(state,action);
            if (!next || !admissible(*next)) return Bad(error,"计划的第一项行动不符合居民变量的取值约束");
            state=std::move(*next);
            out.action=action.name;
            out.reached=Meets(state,goal.require);
            if (out.reached) status="reached";
            break;
        }
        Object properties;
        key=FirstVariable;
        for (const auto& variable:variables_) {
            const auto n=std::get<double>(state.at(key++).StorageValue());
            char digits[64];
            const auto converted=std::to_chars(digits,digits+sizeof(digits),n);
            std::string canonical;
            if (converted.ec!=std::errc{} || core::NormalizeNumber(
                std::string_view(digits,static_cast<std::size_t>(converted.ptr-digits)),canonical)!=core::ValueError::NONE)
                return Bad(error,"居民状态无法保存 "+variable.name);
            properties.emplace_back(variable.name,Value(core::Decimal{std::move(canonical)}));
        }
        out.state=Value(Object{{"role",Value(role_)},{"last",Value(core::Decimal{std::to_string(visible.time)})},
            {"values",Value(std::move(properties))},{"goal",Value(out.goal)},{"action",Value(out.action)},
            {"steps",Value(std::move(steps))},{"status",Value(status)},
            {"expanded",Value(core::Decimal{std::to_string(out.expansions)})},{"reached",Value(out.reached)}});
        return true;
    }
};

class Policies {
    std::map<std::string,Policy> roles_;
public:
    [[nodiscard]] const Policy* Find(const std::string& role) const {
        const auto it=roles_.find(role);
        return it==roles_.end()?nullptr:&it->second;
    }
    bool Read(const Value& payload,std::string& error) {
        const auto* rules=std::get_if<Value::Array>(&payload.data);
        if (!rules || rules->size()>128) {error="居民规则需要不超过 128 项的列表";return false;}
        for (const auto& item:*rules) {
            Policy definition;
            if (!definition.Read(item,error)) return false;
            const auto id=definition.Role();
            if (!roles_.emplace(id,std::move(definition)).second) {error="同一职业只能指定一套行为 "+id;return false;}
        }
        return true;
    }
    bool Load(const std::string& text,std::string& error) {
        if (text.empty()) return true;
        Value source;
        if (core::ParseJson(text,source)!=core::JsonError::NONE) {error="无法读取居民规则";return false;}
        return Read(source,error);
    }
};
} // namespace worldloom::package::construction::resident
