#pragma once

namespace cc::tacky
{

enum class TackyNodeKind
{
    Program,
    Function,
    StaticVariable,
};

class TackyASTNode
{
  public:
    const TackyNodeKind kind;
    int line, column;

    TackyASTNode(TackyNodeKind k, const int line_, const int column_)
        : kind(k), line(line_), column(column_) {};
    virtual ~TackyASTNode() = default;
    TackyNodeKind getKind() const { return kind; }
};

} // namespace cc::tacky
