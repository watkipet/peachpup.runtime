# Block modification and factories

A template is an ordinary, executable block value. A factory is a composite that passes the template and typed replacements to a modifier. Modification returns a new block and shares unchanged children. [Knowledgebase decisions P-272–P-277](https://github.com/watkipet/peachpup.knowledgebase/blob/b55c4f3/architecture/block-modification.md)

```cpp
using namespace peachpup::runtime;

auto prototype = Block::values("String block",
    {{"value", Value{std::string("initial")}}, {"enabled", Value{true}}},
    "example.String");
auto factory = Block::factory("Make string", prototype, {{"value", Type::text}});
auto outputs = EmbeddedRuntime{}.evaluate(factory,
    {{"value", Value{std::string("new text")}}});
auto result = std::get<BlockPtr>(std::get<Value>(outputs.at("block")));
```

The modified block has type `example.String`. The original string remains `initial`, and both blocks share the `enabled` child. Pass the type identifier in place of the prototype to give the factory a typed `template` input. Nominal types use exact identifiers and are checked on connections and at evaluation.

For a work template, connect a stored `parameters` child to the ordinary operation that consumes it. Pass `"parameters"` to the modifier or factory to target that child. The C++ API exposes the same operations through `with_values`, `with_child`, and `with_children`. A child substitution must keep its contract and nominal type. A composite with a native override can explicitly select its logical graph through `without_kernel`.

The serialized factory captures the generative graph and its embedded template. Evaluating it produces a separate block whose realized stored values can also be serialized. Native kernels still need a registered binding for executable restoration. Copying a block definition leaves any running instance and its execution state outside the operation. [Graph persistence](persistence.md)
