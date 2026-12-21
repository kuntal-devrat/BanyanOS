package com.hexadecinull.vineos.ui.components

import com.google.common.truth.Truth.assertThat
import org.junit.Test

class MarkdownParserTest {
    @Test
    fun `headings keep their level`() {
        val blocks = MarkdownParser.parse("# One\n## Two\n### Three")
        assertThat(blocks).containsExactly(MdBlock.Heading(1, "One"), MdBlock.Heading(2, "Two"), MdBlock.Heading(3, "Three")).inOrder()
    }

    @Test
    fun `wrapped lines join into one paragraph`() {
        val blocks = MarkdownParser.parse("first line\nsecond line\n\nnext")
        assertThat(blocks).containsExactly(MdBlock.Paragraph("first line second line"), MdBlock.Paragraph("next")).inOrder()
    }

    @Test
    fun `bullets and numbered items become bullets`() {
        val blocks = MarkdownParser.parse("- a\n* b\n1. c")
        assertThat(blocks).containsExactly(MdBlock.Bullet("a"), MdBlock.Bullet("b"), MdBlock.Bullet("1. c")).inOrder()
    }

    @Test
    fun `table separator rows are dropped and the first row is the header`() {
        val blocks = MarkdownParser.parse("| A | B |\n| --- | --- |\n| 1 | 2 |")
        assertThat(blocks).containsExactly(
            MdBlock.TableRow(listOf("A", "B"), header = true),
            MdBlock.TableRow(listOf("1", "2"), header = false),
        ).inOrder()
    }

    @Test
    fun `a rule is recognised`() {
        assertThat(MarkdownParser.parse("a\n\n---\n\nb")).containsExactly(
            MdBlock.Paragraph("a"),
            MdBlock.Rule,
            MdBlock.Paragraph("b"),
        ).inOrder()
    }

    @Test
    fun `empty input gives no blocks`() {
        assertThat(MarkdownParser.parse("")).isEmpty()
        assertThat(MarkdownParser.parse("\n\n  \n")).isEmpty()
    }
}
