#include <worldloom/sdk/v1/agent.hpp>

namespace worldloom::apps::construction {

AgentContract Protocol() {
    using namespace agent_protocol;
    const auto text=Type("string");
    const auto positive=[](int high) {
        return Value(Value::Object{{"type",Value("integer")},{"minimum",DecI64(1)},{"maximum",DecI64(high)}});
    };
    const auto scalar=Value(Value::Object{{"type",Value(Value::Array{Value("number"),Value("string"),Value("boolean")})}});
    const auto quick = Object({{"op",Choice({"left","right","forward","back","stop"})}},{"op"});
    const auto stride=Object({{"op",Choice({"stride"})},{"x",Type("number")},{"y",Type("number")},{"z",Type("number")},
        {"jump",Type("boolean")},{"drop",Type("boolean")},{"frames",Type("integer")}},{"op"});
    const auto operation=Object({{"op",Choice({"perform"})},{"rule_id",text},{"target_id",text},{"payload",Type("object")}},
        {"op","rule_id","payload"});
    const auto move=Value(Value::Object{{"anyOf",Value(Value::Array{quick,stride,operation})}});
    const auto position=Object({{"x",Type("number")},{"y",Type("number")},{"z",Type("number")},{"radius",Type("number")}},{"x","y"});
    const auto point=Object({{"x",Type("integer")},{"y",Type("integer")},{"z",Type("integer")}},{"x","y"});
    const auto cells=Object({{"key",text},{"kind",text},{"id",Type("integer")},{"product",Type("integer")},
        {"within",positive(48)},{"limit",positive(128)},{"radius",Type("number")},{"at",point},
        {"max_hardness",Type("integer")},{"usable",Type("boolean")},{"interactive",Type("boolean")},
        {"produces",Type("boolean")},{"climbable",Type("boolean")},{"solid",Type("boolean")},
        {"fluid",Type("boolean")},{"hazardous",Type("boolean")}},{});
    const auto until=Object({{"field",text},{"item_id",positive(65535)},{"value",scalar},{"tolerance",Type("number")},
        {"op",Choice({"eq","ne","lt","lte","gt","gte"})}},{"value","op"});
    const auto goal=Object({{"position",position},{"cell",cells},{"then",operation},{"until",until},
        {"follow",Object({{"radius",Type("number")},{"maintain",Type("boolean")}}, {})},
        {"max_depth",positive(32)},{"max_evaluations",positive(32768)}},{});
    return {move,goal,
        {{"cells",Value(Value::Object{{"type",Value("array")},{"items",Type("object")}})},
         {"selected_cell",Type("object")},{"within",IdentifierOrCount()},{"observer",IdentifierOrCount()}},
        "空间世界 status.query.cells 观察当前角色附近可见的地块。key、kind、id、product、max_hardness、solid、interactive、climbable、fluid、hazardous、produces、usable 筛选，at 可指定整数坐标，within 为 1 到 48，三维至多 24，limit 至多 128。"
        "goal.cell 使用同一条件和到达半径 radius，返回目标地块和路线。goal.then 指定抵达后执行的一次 perform，计入步数，选择地块时 payload 坐标自动取自实际目标。按 operations[].commands 的 op 和 arguments 填写 payload。"
        "空间 goal.until 按 item_id 的持有量或角色 measurements 中的 field 指定结果目标，提供 op、value 和可选 tolerance。progress_metric 返回当前读数，持续委托会在未达标时继续行动。"
        "独立队友可以用 goal.follow.radius 靠近玩家。持续委托中可用 maintain=true 到达后继续跟随，仍受轮数限制。"
        "空间世界按 goal.position 的 x、y、可选 z 和 radius 规划路线。act 可提交 1 至 32 个动作，stride 指定各轴输入、起跳与帧数，perform 按 operations 中的 rule_id 和 payload 执行作品开放的行动。"};
}
} // namespace worldloom::apps::construction
