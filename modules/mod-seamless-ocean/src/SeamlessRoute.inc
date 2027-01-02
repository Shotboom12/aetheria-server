// Autopilot to a spot picked on the helm's chart. Included by SeamlessOcean.cpp inside its namespace.
// The route is found on this map only, round land, shallows and map borders; the server then sails the ship along
// it while the captain stays at the wheel. Steering, Stop, damage or anything ahead ends it (StopCourse).

constexpr float RouteReach = 1800.0f;     // the chart's widest view, and a little
constexpr float RoutePad = 250.0f;        // how far round the straight line a way may be looked for
constexpr int RouteLimit = 60000;         // cells tried before giving up
constexpr float RouteLookAhead = 20.0f;

struct RouteChart
{
    Creature* ship;
    float draft, clearance, berth, level, cell, minX, minY;
    int width, height;
    std::vector<int8> seen; // 0 not looked at, 1 open water, 2 open with room to turn, -1 closed

    // Deep enough for the keel at one point, on this map and short of any border.
    bool Deep(float x, float y) const
    {
        Position p(x, y, level);
        if (!p.IsPositionValid() || FindCrossedBoundary(ship->GetMapId(), p))
            return false;

        Map* map = ship->GetMap();
        if (map->GetGridHeight(x, y) > level - 0.5f)
            return false;

        LiquidData liquid = map->GetLiquidData(ship->GetPhaseMask(), x, y, level + 2.0f, 2.0f,
            MAP_LIQUID_TYPE_WATER | MAP_LIQUID_TYPE_OCEAN);
        return liquid.Status != LIQUID_MAP_NO_WATER && liquid.Level - liquid.DepthLevel >= draft &&
            std::abs(liquid.Level - level) <= 3.0f;
    }

    // Room all round: the point, a ring "room" from it, and a second ring half way so a spit cannot hide inside.
    bool Clear(float x, float y, float room) const
    {
        if (!Deep(x, y))
            return false;

        for (int i = 0; i < 16; ++i)
        {
            float a = i * float(M_PI) / 8.0f;
            float reach = i % 2 ? room * 0.55f : room;
            if (!Deep(x + std::cos(a) * reach, y + std::sin(a) * reach))
                return false;
        }
        return true;
    }

    float X(int index) const { return minX + (index % width) * cell; }
    float Y(int index) const { return minY + (index / width) * cell; }

    bool Open(int index)
    {
        if (!seen[index])
        {
            // A ship lying close to a quay or a beach may still leave it.
            float x = X(index), y = Y(index);
            bool close = ship->GetExactDist2d(x, y) < clearance * 3.0f;
            if (close)
                seen[index] = Deep(x, y) ? 1 : -1;
            else
                seen[index] = !Clear(x, y, clearance) ? -1 : Clear(x, y, berth) ? 2 : 1;
        }
        return seen[index] > 0;
    }

    bool Line(Position const& a, Position const& b, float room) const
    {
        float length = a.GetExactDist2d(&b);
        int steps = std::max(1, int(length / (cell * 0.5f)));
        for (int i = 1; i <= steps; ++i)
        {
            float t = float(i) / steps;
            if (!Clear(a.GetPositionX() + t * (b.GetPositionX() - a.GetPositionX()),
                a.GetPositionY() + t * (b.GetPositionY() - a.GetPositionY()), room))
                return false;
        }
        return true;
    }
};

// A* over the water, then pulled tight and with its corners eased. Empty when there is no way.
std::vector<Position> FindRoute(Creature* ship, float goalX, float goalY, std::string& why)
{
    std::vector<Position> route;
    float distance = ship->GetExactDist2d(goalX, goalY);
    if (distance < 30.0f)
        return why = "You are already there.", route;

    if (distance > RouteReach)
        return why = "That is too far to plot. Pick a nearer spot.", route;

    float draft = 8.0f, beam = 6.0f, bow = 20.0f;
    SeamlessShips::HullSize(ship->GetEntry(), draft, beam, bow);

    RouteChart chart;
    chart.ship = ship;
    chart.draft = draft;
    // Never closer than her whole length forward can swing; and, where the water allows it, wider by half the
    // circle she turns in, which also covers the way her stern runs out in a bend.
    float const speed = std::max(10.0f, ship->GetCreatureTemplate()->speed_run * 7.0f);
    float const turning = std::clamp(speed / std::max(0.15f, ship->GetSpeed(MOVE_TURN_RATE)), 12.0f, 90.0f);
    chart.clearance = std::max(beam + 8.0f, bow + 4.0f);
    chart.berth = chart.clearance + turning * 0.5f + beam;
    chart.level = ship->GetPositionZ();
    chart.cell = std::clamp(chart.clearance * 0.75f, 14.0f, 30.0f);
    chart.minX = std::min(ship->GetPositionX(), goalX) - RoutePad;
    chart.minY = std::min(ship->GetPositionY(), goalY) - RoutePad;
    chart.width = int((std::abs(ship->GetPositionX() - goalX) + 2 * RoutePad) / chart.cell) + 1;
    chart.height = int((std::abs(ship->GetPositionY() - goalY) + 2 * RoutePad) / chart.cell) + 1;
    chart.seen.assign(size_t(chart.width) * chart.height, 0);

    // The picked spot may sit on a beach: settle for the nearest open water within 120 yards of it.
    if (!chart.Clear(goalX, goalY, chart.clearance))
    {
        bool found = false;
        for (float ring = chart.cell; ring <= 120.0f && !found; ring += chart.cell)
            for (int i = 0; i < 16 && !found; ++i)
            {
                float a = i * float(M_PI) / 8.0f;
                float x = goalX + std::cos(a) * ring, y = goalY + std::sin(a) * ring;
                if (chart.Clear(x, y, chart.clearance))
                {
                    goalX = x;
                    goalY = y;
                    found = true;
                }
            }
        if (!found)
            return why = "Your ship cannot float there.", route;
    }

    auto cellAt = [&chart](float x, float y)
    {
        int cx = std::clamp(int((x - chart.minX) / chart.cell + 0.5f), 0, chart.width - 1);
        int cy = std::clamp(int((y - chart.minY) / chart.cell + 0.5f), 0, chart.height - 1);
        return cy * chart.width + cx;
    };
    int const start = cellAt(ship->GetPositionX(), ship->GetPositionY());
    int const goal = cellAt(goalX, goalY);
    chart.seen[start] = 1;
    chart.seen[goal] = 1;

    auto guess = [&chart, goal](int index)
    {
        float dx = std::abs(float(index % chart.width - goal % chart.width));
        float dy = std::abs(float(index / chart.width - goal / chart.width));
        return std::max(dx, dy) + 0.41421f * std::min(dx, dy);
    };

    std::vector<float> cost(chart.seen.size(), -1.0f);
    std::vector<int> from(chart.seen.size(), -1);
    std::priority_queue<std::pair<float, int>, std::vector<std::pair<float, int>>, std::greater<>> open;
    cost[start] = 0.0f;
    open.emplace(guess(start), start);

    int tried = 0;
    bool reached = false;
    while (!open.empty() && tried < RouteLimit)
    {
        auto [score, at] = open.top();
        open.pop();
        if (at == goal)
        {
            reached = true;
            break;
        }
        if (score > cost[at] + guess(at) + 0.01f)
            continue; // an older, dearer entry for this cell

        ++tried;
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx)
            {
                int x = at % chart.width + dx, y = at / chart.width + dy;
                if ((!dx && !dy) || x < 0 || y < 0 || x >= chart.width || y >= chart.height)
                    continue;

                int next = y * chart.width + x;
                if (!chart.Open(next))
                    continue;

                // Tight water costs three times as much, so a wider way round wins when there is one.
                float price = cost[at] + (dx && dy ? 1.41421f : 1.0f) * (chart.seen[next] == 2 ? 1.0f : 3.0f);
                if (cost[next] >= 0.0f && cost[next] <= price)
                    continue;

                cost[next] = price;
                from[next] = at;
                open.emplace(price + guess(next), next);
            }
    }

    if (!reached)
        return why = "No way there by water that your ship can take.", route;

    std::vector<Position> path;
    std::vector<bool> wide;
    path.emplace_back(goalX, goalY, chart.level);
    wide.push_back(chart.Clear(goalX, goalY, chart.berth));
    for (int at = from[goal]; at >= 0 && at != start; at = from[at])
    {
        path.emplace_back(chart.X(at), chart.Y(at), chart.level);
        wide.push_back(chart.seen[at] == 2);
    }
    path.emplace_back(ship->GetPositionX(), ship->GetPositionY(), chart.level);
    wide.push_back(chart.Clear(ship->GetPositionX(), ship->GetPositionY(), chart.berth));
    std::reverse(path.begin(), path.end());
    std::reverse(wide.begin(), wide.end());

    // Pull tight: from each point, steer for the farthest one that can be reached in a straight line.
    std::vector<Position> tight{ path.front() };
    for (size_t i = 0; i + 1 < path.size();)
    {
        size_t next = path.size() - 1;
        // A short cut keeps the wide berth wherever the way it replaces had it.
        auto room = [&wide, &chart, i](size_t last)
        {
            for (size_t k = i; k <= last; ++k)
                if (!wide[k])
                    return chart.clearance;
            return chart.berth;
        };
        while (next > i + 1 && !chart.Line(path[i], path[next], room(next)))
            --next;
        tight.push_back(path[next]);
        i = next;
    }

    // Ease each corner into a curve as wide as her turn. A curve cuts inside its corner, so each one is looked
    // over and drawn in again if it would take her too near the land.
    route.push_back(tight.front());
    for (size_t i = 1; i + 1 < tight.size(); ++i)
    {
        Position const& corner = tight[i];
        std::vector<Position> bend;
        for (float reach = turning; reach >= 4.0f && bend.empty(); reach *= 0.5f)
        {
            auto towards = [&corner, &chart, reach](Position const& other)
            {
                float length = corner.GetExactDist2d(&other);
                float t = length > 0.0f ? std::min(reach, length * 0.45f) / length : 0.0f;
                return Position(corner.GetPositionX() + t * (other.GetPositionX() - corner.GetPositionX()),
                    corner.GetPositionY() + t * (other.GetPositionY() - corner.GetPositionY()), chart.level);
            };
            Position in = towards(tight[i - 1]), out = towards(tight[i + 1]);
            for (int step = 0; step <= 8; ++step)
            {
                float t = step / 8.0f, u = 1.0f - t;
                float x = u * u * in.GetPositionX() + 2 * u * t * corner.GetPositionX() + t * t * out.GetPositionX();
                float y = u * u * in.GetPositionY() + 2 * u * t * corner.GetPositionY() + t * t * out.GetPositionY();
                if (!chart.Clear(x, y, chart.clearance))
                {
                    bend.clear();
                    break;
                }
                bend.emplace_back(x, y, chart.level);
            }
        }
        if (bend.empty())
            route.push_back(corner);
        else
            route.insert(route.end(), bend.begin(), bend.end());
    }
    route.push_back(tight.back());
    return route;
}

void EndRoute(Player* player, Creature* ship, BoundaryState* state, char const* why)
{
    StopCourse(ship, state);
    if (why)
        ChatHandler(player->GetSession()).SendNotification("{}", why);
}

// While the captain sits at the wheel on a route: has she arrived, is she being shot at, is something ahead?
void RouteTick(Player* player, Creature* ship, BoundaryState* state)
{
    if (!player->IsAlive() || SeamlessShips::UnderFire(ship))
        return EndRoute(player, ship, state, "Autopilot off: you are under attack.");

    if (ship->GetExactDist2d(&state->routeEnd) < 12.0f)
        return EndRoute(player, ship, state, "Autopilot: you have arrived.");

    float heading = ship->GetOrientation();
    Position ahead(ship->GetPositionX() + RouteLookAhead * std::cos(heading),
        ship->GetPositionY() + RouteLookAhead * std::sin(heading), ship->GetPositionZ(), heading);
    if (!SeamlessShips::ClearRoute(ship, ahead))
        return EndRoute(player, ship, state, "Autopilot off: something is in the way.");
}
