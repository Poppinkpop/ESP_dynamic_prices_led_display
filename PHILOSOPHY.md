# Project Philosophy

## It's not about the LEDs

When I started building this project, I quickly discovered that reading
electricity prices was not the difficult part. Helping the rest of the
household use that information was.

I enjoy graphs, dashboards and statistics. I like to know exactly when
electricity is cheap and when it is expensive. Many Home Assistant and
ESPHome users probably feel the same.

The rest of my family does not.

And that's perfectly fine.

They have other interests and priorities. They don't want to study
hourly electricity prices before switching on the dishwasher or the
washing machine. They simply want to know one thing:

**Is this a good moment to use electricity?**

That realization became the starting point of this project.

## From information to intuition

This project presents the same information in two different ways.

The graphical display is for people who enjoy numbers and graphs.

The LEDs are for everyone else.

Almost everyone instinctively understands that green means "good" and
red means "better wait". No explanation is needed. One quick glance is
enough.

The exact price thresholds are completely configurable. They depend on
your electricity contract, your preferences and your own definition of
what is considered cheap or expensive.

The numbers themselves are not the important part.

The important part is that the LEDs translate complex pricing data into
an intuitive signal that the entire household can understand.

A good example is the "cheapest hours" highlight in the graph: it marks
the best window to run something like the washing machine or an EV
charger. That is genuinely useful information, but it stays out of the
LEDs on purpose. Two signals competing for the same two colors would
undermine the one thing the LEDs are good at — answering a single
question at a glance. The graph is where that kind of planning belongs;
the LEDs keep doing what they already do well.

## Less thinking, better decisions

One design goal was to reduce cognitive load.

People should not have to open an app, read a graph or remember the
current electricity price before deciding whether to start an appliance.

The display answers that question instantly.

By making the desired action easy, the system becomes much more likely
to influence everyday behaviour.

## A little psychology goes a long way

The technical part of this project is relatively straightforward.

The real challenge is changing behaviour.

People respond much better to positive reinforcement than to constant
warnings.

If the LEDs are red most of the time, they quickly become background
noise and eventually get ignored.

For that reason, I recommend **not** starting with mathematically
perfect price thresholds.

Instead, choose thresholds that allow the LEDs to show green a little
more often.

Frequent positive feedback helps people build new habits. Once family
members naturally start checking the LEDs before using electricity, the
behaviour has begun to establish itself.

Only then should you gradually lower the thresholds until they match
your preferred price levels.

Small adjustments over time are far easier to accept than strict rules
from day one.

## Technology serves people

Many home automation projects focus on collecting more data.

This project focuses on making that data useful for the entire
household.

The goal is not to build another dashboard.

The goal is to help people make better decisions without asking them to
think about electricity prices all day.

If this project succeeds, your family members won't know the current
EPEX price.

They won't need to.

They will simply notice the LEDs, adapt their behaviour almost
automatically, and everyone benefits.

Technology is at its best when it quietly helps people make better
decisions.

So don't just be a technology enthusiast.

Be a thoughtful designer, understand a little psychology, and let your
home help your family build smarter energy habits.
